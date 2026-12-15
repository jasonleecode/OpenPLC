"""Link a bounded IEC call graph to the existing typed, scan-ordered frontend.

Keep tokens at their source locations throughout inlining. Every FB declaration
owns a frame, every FUNCTION invocation owns fresh, initialized locals. No call
stack, dynamic linking or backward jumps are needed on the controller.
"""
from dataclasses import dataclass, field, replace
from functools import reduce
from math import gcd
import re

from tizi_ucode import BANK, BLOCK, Frontend, duration, tokenize
from tizi_values import ValueTypes, ALIASES
from tizi_control import lower_control
from tizi_resource import FIRMWARE


def code(at, text):
    return [replace(at, text=t.text) for t in tokenize(text, []) if t.text != "<EOF>"]


def text(tokens):
    return " ".join(t.text for t in tokens)


@dataclass
class Variable:
    name: object
    kind: str
    group: str = "VAR"
    modifier: str = ""
    location: str = ""
    init: str = ""


@dataclass
class Unit:
    name: object
    kind: str
    variables: dict
    body: list
    end: int
    result: str = ""


@dataclass
class Frame:
    unit: Unit
    path: str
    names: dict = field(default_factory=dict)
    children: dict = field(default_factory=dict)


def arguments(seq, start):
    """Split a call on top-level commas, returning the index after its ')'."""
    parts, depth, begin = [], 0, start + 1
    for i in range(begin, len(seq)):
        word = seq[i].text
        if word == "(":
            depth += 1
        elif word == ")" and depth:
            depth -= 1
        elif not depth and word in (",", ")"):
            if begin < i:
                parts.append(seq[begin:i])
            elif parts or word == ",":
                raise seq[i].error("empty argument")
            if word == ")":
                return parts, i + 1
            begin = i + 1
    raise seq[start].error("missing closing parenthesis")


class Linker(Frontend):
    def __init__(self, source):
        super().__init__(source)
        self.values = ValueTypes()
        self.units = {}
        self.globals = {}
        self.layouts = {}
        self.compound_roots = set()
        self.tasks = {}
        self.instances = []
        self.decls = []
        self.paths = {}
        self.output = []
        self.constants = set()
        self.types = {}
        self.debug_probes = []
        self.probe_instances = {}
        self.call_lines = {}
        self.serial = 0
        self.frames = []

    def scalar(self, kind):
        return kind in BANK or self.values.special(kind)

    def bound(self):
        sign = -1 if self.accept("-") else 1
        value = self.take()
        if not value.text.isdigit() or len(value.text) > 10 or not -2147483648 <= sign*int(value.text) <= 2147483647:
            raise value.error("invalid array bound")
        return sign * int(value.text)

    def layout(self, depth=0):
        """Return immutable (path suffix, scalar type, default) leaves in source order."""
        at = self.current
        if depth >= 16:
            raise at.error("compound type nesting limit exceeded")
        if self.accept("ARRAY"):
            self.take("[")
            prefixes = [""]
            while True:
                low = self.bound()
                self.take(".")
                self.take(".")
                high = self.bound()
                if high < low or high - low >= 255 or len(prefixes)*(high-low+1) > 1024:
                    raise at.error("invalid or oversized array range")
                prefixes = [p + ("," if p else "[") + str(i) for p in prefixes for i in range(low, high+1)]
                if not self.accept(","):
                    break
            self.take("]")
            self.take("OF")
            element = self.layout(depth+1)
            if len(prefixes)*len(element) > 1024:
                raise at.error("too many expanded variables")
            leaves = [(p + "]" + suffix, kind, init) for p in prefixes for suffix, kind, init in element]
        elif self.accept("STRUCT"):
            fields, leaves = set(), []
            while not self.accept("END_STRUCT"):
                names = [self.name()]
                while self.accept(","):
                    names.append(self.name())
                self.take(":")
                field = self.layout(depth+1)
                self.take(";")
                for name in names:
                    if name.text in fields:
                        raise name.error(f"duplicate variable {name.text}")
                    fields.add(name.text)
                    leaves.extend(("." + name.text + suffix, kind, init) for suffix, kind, init in field)
                    if len(leaves) > 1024:
                        raise name.error("too many expanded variables")
            if not leaves:
                raise at.error("empty STRUCT")
        else:
            kind = self.name().text
            kind = ALIASES.get(kind, kind) if kind != "D" else kind
            if kind in ("STRING", "WSTRING"):
                size = 80
                if self.accept("["):
                    size = self.bound()
                    self.take("]")
                kind = self.values.string_type(size, at, kind)
            leaves = self.layouts.get(kind, [("", kind, "")])
        if self.accept(":="):
            if leaves[0][0]:
                raise at.error("compound initializer is not supported")
            sign = self.take().text if self.current.text in ("+", "-") else ""
            leaves = [("", leaves[0][1], sign + self.take().text)]
        if leaves[0][0]:
            for _, kind, _ in leaves:
                if not self.scalar(kind):
                    raise at.error(f"unsupported type {kind}")
        return leaves

    def groups(self, groups):
        variables, roots = {}, set()
        while self.current.text in groups:
            group = self.take().text
            modifier = self.take().text if self.current.text in ("CONSTANT", "RETAIN", "NON_RETAIN") else ""
            while not self.accept("END_VAR"):
                names = [self.name()]
                while self.accept(","):
                    names.append(self.name())
                location = self.take().text if self.accept("AT") else ""
                self.take(":")
                declared = self.current.text
                leaves = self.layout()
                self.take(";")
                if location and leaves[0][0]:
                    raise names[0].error("compound AT mapping is not supported")
                for name in names:
                    if name.text in roots:
                        raise name.error(f"duplicate variable {name.text}")
                    roots.add(name.text)
                    if leaves[0][0]:
                        self.compound_roots.add(name.text)
                    if len(variables) + len(leaves) > 1024:
                        raise name.error("too many expanded variables")
                    for suffix, kind, init in leaves:
                        leaf = replace(name, text=name.text + suffix)
                        if group in ("VAR_EXTERNAL", "VAR_IN_OUT") and (suffix or
                                (declared in self.layouts and init == self.layouts[declared][0][2])):
                            init = ""
                        variables[leaf.text] = Variable(leaf, kind, group, modifier, location, init)
        return variables

    def read(self):
        while self.accept("TYPE"):
            while not self.accept("END_TYPE"):
                name = self.name()
                if (name.text in self.layouts or self.scalar(name.text) or name.text in BLOCK or
                        name.text in ("STRING", "WSTRING", "TIME_OF_DAY", "DATE_AND_TIME")):
                    raise name.error(f"duplicate type {name.text}")
                self.take(":")
                if self.accept("("):
                    members = []
                    while True:
                        member = self.name()
                        if member.text in members or member.text in ("TRUE", "FALSE") or len(members) >= 32768:
                            raise member.error(f"invalid enum member {member.text}")
                        members.append(member.text)
                        if not self.accept(","):
                            break
                    self.take(")")
                    self.values.enums[name.text] = members
                    initial = self.take().text if self.accept(":=") else ""
                    if initial and initial.removeprefix(name.text+"#") not in members:
                        raise name.error(f"unknown enum member {initial}")
                    leaves = [("", name.text, initial)]
                else:
                    leaves = self.layout()
                if not self.scalar(leaves[0][1]):
                    raise name.error(f"unsupported type {leaves[0][1]}")
                self.layouts[name.text] = leaves
                self.take(";")
        while self.current.text in ("PROGRAM", "FUNCTION", "FUNCTION_BLOCK"):
            kind = self.take().text
            name = self.name()
            if name.text in self.units or name.text in BLOCK:
                raise name.error(f"duplicate POU {name.text}")
            result = ""
            if kind == "FUNCTION":
                self.take(":")
                output = self.layout()
                result = "$COMPOUND" if output[0][0] else output[0][1]
                if result != "$COMPOUND" and not self.scalar(result):
                    raise name.error(f"unsupported type {result}")
            variables = self.groups(("VAR", "VAR_INPUT", "VAR_OUTPUT", "VAR_TEMP", "VAR_IN_OUT", "VAR_EXTERNAL"))
            if result == "$COMPOUND":
                self.compound_roots.add(name.text)
                for suffix, scalar, initial in output:
                    key = name.text + suffix
                    if key in variables:
                        raise name.error("function result conflicts with local variable")
                    variables[key] = Variable(replace(name, text=key), scalar, group="VAR_TEMP", init=initial)
            body = []
            while self.current.text != "END_" + kind:
                body.append(self.take())
            end = self.take()
            self.units[name.text] = Unit(name, kind, variables, body, end.line, result)
        # An IL accumulator may reference an output of a later FB definition.
        for unit in self.units.values():
            body = unit.body
            if body and body[0].text in ("INITIAL_STEP", "STEP"):
                unit.body = lower_sfc(unit)
            elif body and (body[0].text in ("LD", "LDN", "CAL") or
                           len(body) > 1 and body[1].text == ":"):
                unit.body = [replace(t, il=True) for t in lower_il(unit, self.units)]
            if any(t.text in ("CASE", "FOR", "WHILE", "REPEAT", "EXIT", "ELSIF") for t in unit.body):
                unit.body = lower_control(unit, self.values.enums)
        self.take("CONFIGURATION")
        self.name()
        self.config_globals = self.groups(("VAR_GLOBAL",))
        self.resources = {}
        while self.current.text == "RESOURCE":
            self.resource()
        if not self.resources:
            raise self.current.error("expected RESOURCE")
        self.take("END_CONFIGURATION")
        if self.current.text != "<EOF>":
            raise self.current.error("only one configuration is supported")

    def resource(self):
        self.take("RESOURCE")
        resource = self.name().text
        if resource in self.resources:
            raise self.current.error(f"duplicate resource {resource}")
        self.tasks = {}
        self.globals = {}
        self.take("ON")
        self.take("PLC")
        for key, var in self.groups(("VAR_GLOBAL",)).items():
            if key in self.config_globals or key in self.globals:
                raise var.name.error(f"duplicate variable {key}")
            self.globals[key] = var
        programs = []
        while self.current.text in ("TASK", "PROGRAM"):
            if self.accept("TASK"):
                task = self.name()
                if task.text in self.tasks:
                    raise task.error(f"duplicate task {task.text}")
                self.take("(")
                trigger = self.take()
                if trigger.text not in ("INTERVAL", "SINGLE", "STARTUP"):
                    raise trigger.error("expected INTERVAL, SINGLE or STARTUP")
                self.take(":=")
                event = ""
                if trigger.text == "INTERVAL":
                    ms = duration(self.take())
                elif trigger.text == "SINGLE":
                    event = self.name().text
                    ms = 10
                else:
                    self.take("TRUE")
                    ms = 10
                for word in (",", "PRIORITY", ":="):
                    self.take(word)
                priority = self.take()
                if not ms or not priority.text.isdigit() or int(priority.text) > 65535:
                    raise task.error("invalid task period or priority")
                watchdog = 0
                if self.accept(","):
                    self.take("WATCHDOG")
                    self.take(":=")
                    watchdog = duration(self.take())
                    if not watchdog:
                        raise task.error("watchdog must be positive")
                self.take(")")
                self.take(";")
                self.tasks[task.text] = dict(name=task.text, period_ms=ms, priority=int(priority.text),
                    trigger=trigger.text, event=event, watchdog_ms=watchdog, programs=[])
            else:
                self.take("PROGRAM")
                instance = self.name()
                task = self.name() if self.accept("WITH") else None
                self.take(":")
                program = self.name()
                self.take(";")
                programs.append((instance, task, program))
        self.take("END_RESOURCE")
        seen = set()
        for inst, task, program in programs:
            if inst.text in seen:
                raise inst.error(f"duplicate program instance {inst.text}")
            seen.add(inst.text)
            if program.text not in self.units or self.units[program.text].kind != "PROGRAM":
                raise program.error(f"unknown program {program.text}")
            if task and task.text not in self.tasks:
                raise task.error(f"unknown task {task.text}")
            if not task:
                self.tasks.setdefault("$DEFAULT", dict(name="$DEFAULT", period_ms=10, priority=0, programs=[]))
            self.tasks[task.text if task else "$DEFAULT"]["programs"].append(dict(path=inst.text, pou=program.text))
        if not programs:
            raise self.current.error("expected PROGRAM instance")
        for task in self.tasks.values():
            if not task["programs"]:
                raise self.current.error(f"expected PROGRAM for task {task['name']}")
            task["resource"] = resource
        self.resources[resource] = self.globals, list(self.tasks.values())

    def declare(self, var, path):
        if not self.scalar(var.kind) and var.kind not in BLOCK:
            raise var.name.error(f"unsupported type {var.kind}")
        self.serial += 1
        if self.serial > 1024:
            raise var.name.error("too many expanded variables")
        key = f"_UC{self.serial}"
        self.paths[key] = path
        self.types[key] = var.kind
        prefix = "VAR RETAIN" if var.modifier == "RETAIN" else "VAR"
        if var.modifier == "CONSTANT":
            self.constants.add(key)
        addr = " AT " + var.location if var.location else ""
        kind, initial = var.kind, var.init
        if self.values.special(kind):
            kind, initial = self.values.declare(self, key, var, path)
        init = " := " + initial if initial else ""
        self.decls.extend(code(var.name, f"{prefix} {key}{addr} : {kind}{init}; END_VAR"))
        return key

    def frame(self, unit, path, stack=()):
        if unit.name.text in stack or len(stack) >= 24:
            raise unit.name.error(f"recursive or excessively deep POU call {unit.name.text}")
        if len(self.instances) >= 256:
            raise unit.name.error("too many POU instances")
        frame = Frame(unit, path)
        self.instances.append(dict(path=path, pou=unit.name.text))
        if unit.result and unit.result != "$COMPOUND":
            if unit.name.text in unit.variables:
                raise unit.name.error("function result conflicts with local variable")
            frame.names[unit.name.text] = self.declare(Variable(unit.name, unit.result), path + ".RESULT")
        for name, var in unit.variables.items():
            full = path + "." + name
            if var.group == "VAR_IN_OUT":
                if not self.scalar(var.kind) or var.init or var.location or var.modifier:
                    raise var.name.error("VAR_IN_OUT requires an uninitialized scalar")
                continue  # Bind the caller's variable directly at each call site.
            if var.group == "VAR_EXTERNAL":
                target = self.globals.get(name)
                if not target or target.kind != var.kind or var.init or var.location:
                    raise var.name.error(f"unknown or incompatible external variable {name}")
                frame.names[name] = self.global_names[name]
            elif var.kind in self.units and self.units[var.kind].kind == "FUNCTION_BLOCK":
                if unit.result or var.group != "VAR" or var.location or var.init or var.modifier:
                    raise var.name.error("function block instance requires a local VAR")
                frame.children[name] = self.frame(self.units[var.kind], full, stack + (unit.name.text,))
            else:
                if unit.result and (var.kind in BLOCK or var.location or var.modifier == "RETAIN"):
                    raise var.name.error("FUNCTION cannot own persistent state")
                frame.names[name] = self.declare(var, full)
        for line, probe, signal in self.probes:
            if unit.name.line <= line <= unit.end:
                def lookup(match):
                    return self.resolve(frame, match[0].split("."), unit.name, probe=True)
                value = re.sub(r"[A-Z_][A-Z_0-9]*(?:\.[A-Z_][A-Z_0-9]*)*", lookup, signal)
                key = path + "." + probe
                self.debug_probes.append((line, key, value))
                child = frame.children.get(signal.partition(".")[0])
                if child:
                    self.probe_instances[key] = child.path
        return frame

    def members(self, variables, root):
        if root not in self.compound_roots:
            return []
        return [key for key in variables if key.startswith((root + ".", root + "["))]

    def resolve(self, frame, names, at, probe=False):
        while len(names) > 1 and names[0] in frame.children:
            frame = frame.children[names[0]]
            names = names[1:]
            var = frame.unit.variables.get(".".join(names)) or frame.unit.variables.get(names[0])
            if not var or var.group not in ("VAR_INPUT", "VAR_OUTPUT"):
                if probe:
                    return ""
                raise at.error(f"unknown or private port {names[0]}")
        path = ".".join(names)
        if path in frame.names:
            return frame.names[path]
        root = names[0].partition("[")[0]
        if not probe and self.members(frame.names, root):
            raise at.error(f"invalid field or array index {path}")
        key = frame.names.get(names[0])
        if not key:
            if not probe and names[0] in self.paths:
                raise at.error(f"unknown variable {names[0]}")
            return path
        return ".".join([key, *names[1:]])

    def reference(self, frame, seq, start):
        """Parse a qualified path. A variable index selects a statically bounded MUX."""
        at = seq[start]
        path, i, dynamic = at.text, start+1, []
        while i < len(seq):
            if seq[i].text == "." and i+1 < len(seq):
                path += "." + seq[i+1].text
                i += 2
            elif seq[i].text == "[":
                i += 1
                path += "["
                while True:
                    begin, depth = i, 0
                    while i < len(seq):
                        word = seq[i].text
                        if not depth and word in ("]", ","):
                            break
                        depth += (word in ("[", "(")) - (word in ("]", ")"))
                        if depth < 0 or depth > 32:
                            raise at.error("invalid array index")
                        i += 1
                    terms = seq[begin:i]
                    expr = "".join(t.text for t in terms)
                    if re.fullmatch(r"-?[0-9]{1,10}", expr):
                        path += str(int(expr))
                    elif terms and len(dynamic) < 8:
                        value = self.expression_tokens(frame, terms, (frame.unit.name.text,))
                        kinds = {self.types[t.text] for t in value if t.text in self.types}
                        if kinds - {"INT", "DINT"}:
                            raise terms[0].error("array index requires INT or DINT")
                        kind = "DINT" if "DINT" in kinds or any(t.text.startswith("DINT#") for t in terms) else "INT"
                        dynamic.append((text(value), kind))
                        path += "?"
                    else:
                        raise at.error("invalid array index")
                    if i >= len(seq) or seq[i].text not in ("]", ","):
                        raise at.error("invalid array index")
                    path += seq[i].text
                    i += 1
                    if path.endswith("]"):
                        break
            else:
                break
        if not dynamic:
            return self.resolve(frame, path.split("."), at), i, None
        match = re.compile(r"(-?[0-9]+)".join(map(re.escape, path.split("?"))))
        choices = [(tuple(map(int, m.groups())), key) for name, key in frame.names.items() if (m := match.fullmatch(name))]
        if not choices or len(choices) > 255:
            raise at.error(f"invalid field or array index {path}")
        choices.sort()
        index = ""
        for axis, (expr, kind) in enumerate(dynamic):
            current = f"INT_TO_DINT({expr})" if kind == "INT" else expr
            bounds = sorted({coord[axis] for coord, _ in choices})
            low = bounds[0]
            if low:
                current = f"({current} - DINT#{low})"
            if len(dynamic) > 1:
                # Check each coordinate before flattening; a high second
                # coordinate must not silently alias the following row.
                valid = ", ".join(f"DINT#{k}" for k in range(len(bounds)))
                current = f"MUX({current}, {valid})"
            index = f"({index} * DINT#{len(bounds)} + {current})" if index else current
        if len(dynamic) > 1:
            low = 0
        slots = [slot for _, slot in choices]
        return f"MUX({index}, {', '.join(slots)})", i, (index, slots, low)

    def indexed_store(self, frame, at, selection, rhs, stack):
        index, slots, low = selection
        if any(key in self.constants for key in slots):
            raise at.error("constant is read-only")
        # Validate before evaluating the RHS. Freeze both operands for self-indexed writes.
        checked = self.declare(Variable(at, "INT"), frame.path + f".$INDEX{self.serial}")
        options = ", ".join(str(k) for k in range(len(slots)))
        self.assign(at, checked, code(replace(at, array_low=low), f"MUX({index}, {options})"))
        value = self.declare(Variable(at, self.types[slots[0]]), frame.path + f".$VALUE{self.serial}")
        self.assign(at, value, self.expression_tokens(frame, rhs, stack))
        for k, slot in enumerate(slots):
            self.output.extend(code(at, f"IF {checked} = {k} THEN {slot} := {value}; END_IF;"))

    def expression_tokens(self, frame, seq, stack):
        result, i = [], 0
        while i < len(seq):
            token = seq[i]
            word = token.text
            i += 1
            if word in frame.names and ("[" in word or "." in word):
                result.append(replace(token, text=frame.names[word]))
                continue
            if i < len(seq) and seq[i].text == "(" and word in self.units:
                fn = self.units[word]
                if not fn.result:
                    raise token.error(f"{word} is not a FUNCTION")
                parts, i = arguments(seq, i)
                child = self.frame(fn, frame.path + f".{word}_{self.serial+1}", stack)
                self.invoke(frame, child, token, parts, stack)
                if fn.result == "$COMPOUND":
                    tail = word
                    while i+1 < len(seq) and seq[i].text == ".":
                        tail += "." + seq[i+1].text
                        i += 2
                    if tail not in child.names:
                        raise token.error("select a field or assign the complete result")
                    word = tail
                result.append(replace(token, text=child.names[word]))
            elif i < len(seq) and seq[i].text == ":=" and result and result[-1].text in ("(", ","):
                result.append(token)  # named input of a built-in function or block
            elif re.fullmatch(r"[A-Z_][A-Z_0-9]*", word):
                operand, i, selection = self.reference(frame, seq, i-1)
                if selection:
                    token = replace(token, array_low=selection[2])
                result.extend(code(token, operand))
            else:
                result.append(token)
        return result

    def assign(self, at, dest, value):
        if dest in self.constants:
            raise at.error("constant is read-only")
        self.output.extend(code(at, dest + " :=") + value + code(at, ";"))

    def pair_members(self, target, formal, source, actual):
        left, right = formal.text, actual.text
        dest = self.members(target.unit.variables, left)
        src = self.members(source.unit.variables, right)
        def signature(unit, root, names):
            return [(name[len(root):], unit.variables[name].kind) for name in names]
        if not dest or signature(target.unit, left, dest) != signature(source.unit, right, src):
            raise actual.error("incompatible compound types")
        return zip(dest, src)

    def expand_arguments(self, caller, child, at, parts, inputs):
        roots = list(dict.fromkeys(re.split(r"[.\[]", key)[0] for key in inputs))
        expanded = []
        for i, part in enumerate(parts):
            named = len(part) > 1 and part[1].text in (":=", "=>")
            formal = part[0] if named else replace(at, text=roots[i] if i < len(roots) else "")
            if not self.members(child.unit.variables, formal.text):
                expanded.append(part)
                continue
            arg = part[2:] if named else part
            if len(arg) != 1:
                raise formal.error("compound argument requires a variable")
            for dest, src in self.pair_members(child, formal, caller, arg[0]):
                prefix = [replace(formal, text=dest), part[1]] if named else []
                expanded.append(prefix + [replace(arg[0], text=src)])
        return expanded

    def invoke(self, caller, child, at, parts, stack):
        self.call_lines.setdefault(child.path, []).append(at.line)
        unit = child.unit
        inputs = [key for key, var in unit.variables.items() if var.group in ("VAR_INPUT", "VAR_IN_OUT")]
        if self.compound_roots:
            parts = self.expand_arguments(caller, child, at, parts, inputs)
        seen, copies, writes = set(), [], []
        aliases = {}
        named = None
        for index, part in enumerate(parts):
            is_named = len(part) > 1 and part[1].text in (":=", "=>")
            if named is not None and named != is_named:
                raise at.error("cannot mix named and positional inputs")
            named = is_named
            name = part[0].text if named else inputs[index] if index < len(inputs) else ""
            var = unit.variables.get(name)
            output = named and part[1].text == "=>"
            if name in seen or not var or (var.group != "VAR_OUTPUT" if output else name not in inputs):
                raise part[0].error(f"invalid or duplicate argument {name}")
            seen.add(name)
            expr = self.expression_tokens(caller, part[2:] if named else part, stack)
            if output or var.group == "VAR_IN_OUT":
                if len(expr) != 1 or expr[0].text not in caller.names.values():
                    raise at.error(f"{name} requires a writable variable")
                actual = expr[0].text
                if actual in self.constants:
                    raise at.error("constant is read-only")
                if not output:
                    if self.types[actual] != var.kind:
                        raise at.error(f"expected {var.kind}, got {self.types[actual]}")
                    aliases[name] = actual
                    continue
                writes.append((actual, child.names[name]))
            if not output:
                copies.append((name, expr))
        for key in inputs:
            if key not in seen and (unit.result or unit.variables[key].group == "VAR_IN_OUT"):
                raise at.error(f"missing argument {key}")
        # All FB input expressions see the same pre-call state, even on swaps.
        for i, (name, expr) in enumerate(copies):
            if any(t.text in child.names.values() for t in expr):
                temp = self.declare(Variable(at, unit.variables[name].kind), child.path + f".$ARG{self.serial}")
                self.assign(at, temp, expr)
                copies[i] = name, code(at, temp)
        for key, value in copies:
            self.assign(at, child.names[key], value)
        if aliases:
            # Other calls to this instance may bind different actual parameters.
            child = replace(child, names={**child.names, **aliases})
        self.run_frame(child, stack, at)
        for dest, src in writes:
            self.assign(at, dest, code(at, src))

    def run_frame(self, frame, stack, caller=None):
        unit = frame.unit
        frame_id = len(self.frames)
        if frame_id >= 512 or len(self.output) > 50000:
            raise unit.name.error("expanded program too large")
        # Distinct invocations may share the same FB storage but have different
        # call sites. Keep the ancestry in the host map, outside the image.
        entry = dict(path=frame.path, pou=unit.name.text)
        if caller is not None:
            entry.update(parent=caller.frame, line=caller.line, column=caller.column)
        self.frames.append(entry)
        stack = stack + (unit.name.text,)
        reset = [v for v in unit.variables.values() if v.group == "VAR_TEMP" or
                 (unit.result and v.group in ("VAR", "VAR_OUTPUT") and v.modifier != "CONSTANT")]
        if unit.result and unit.result != "$COMPOUND":
            reset.append(Variable(unit.name, unit.result))
        for v in reset:
            zero = {"BOOL": "FALSE", "TIME": "T#0ms", "REAL": "0.0"}.get(v.kind, self.values.default(v.kind))
            at = replace(v.name, frame=frame_id)
            self.assign(at, frame.names[v.name.text], code(at, v.init or zero))
        body = [replace(token, frame=frame_id) for token in unit.body]
        i = depth = 0
        while i < len(body):
            at = body[i]
            if at.text in ("END_IF", "ELSE"):
                depth -= at.text == "END_IF"
                if depth < 0 or (at.text == "ELSE" and not depth):
                    raise at.error("unexpected conditional delimiter")
                self.output.append(at)
                i += 1
                if at.text == "END_IF":
                    if i >= len(body) or body[i].text != ";":
                        raise at.error("expected ; after END_IF")
                    self.output.append(body[i])
                    i += 1
                continue
            stop = "THEN" if at.text == "IF" else ";"
            end = i
            while end < len(body) and body[end].text != stop:
                end += 1
            if end == len(body):
                raise at.error(f"expected {stop}")
            seq = body[i:end]
            if stop == "THEN":
                depth += 1
            if at.text in frame.children and len(seq) > 1 and seq[1].text == "(":
                parts, close = arguments(seq, 1)
                if close != len(seq):
                    raise at.error("unexpected tokens after function block call")
                self.invoke(frame, frame.children[at.text], at, parts, stack)
            else:
                if len(seq) > 1 and seq[1].text in ("[", ".") and ":=" in [t.text for t in seq]:
                    _, pos, selection = self.reference(frame, seq, 0)
                    if selection and pos < len(seq) and seq[pos].text == ":=":
                        self.indexed_store(frame, at, selection, seq[pos+1:], stack)
                        i = end + 1
                        continue
                if len(seq) >= 3 and seq[1].text == ":=" and self.members(frame.names, at.text):
                    source = frame
                    if len(seq) > 3:
                        fn = self.units.get(seq[2].text)
                        if not fn or fn.result != "$COMPOUND" or seq[3].text != "(":
                            raise seq[2].error("expected compound variable or function")
                        args, close = arguments(seq, 3)
                        if close != len(seq):
                            raise seq[2].error("unexpected tokens after function result")
                        source = self.frame(fn, frame.path + f".{fn.name.text}_{self.serial+1}", stack)
                        self.invoke(frame, source, seq[2], args, stack)
                    for dest, src in self.pair_members(frame, at, source, seq[2]):
                        self.assign(at, frame.names[dest], code(at, source.names[src]))
                    i = end + 1
                    continue
                flat = self.expression_tokens(frame, seq, stack)
                if flat[0].text in self.constants and len(flat) > 1 and flat[1].text == ":=":
                    raise at.error("constant is read-only")
                # Legacy PLCopen action bodies often encode BOOL as 0 or 1.
                if (len(seq) == 3 and seq[1].text == ":=" and seq[2].text in ("0", "1")
                        and at.text in unit.variables and unit.variables[at.text].kind == "BOOL"):
                    flat[-1] = replace(seq[2], text="TRUE" if seq[2].text == "1" else "FALSE")
                self.output.extend(flat + [body[end]])
            i = end + 1
        if depth:
            raise unit.name.error("missing END_IF")

    def link(self, front):
        self.read()
        shared = {key: self.declare(var, "GLOBAL." + key) for key, var in self.config_globals.items()}
        tasks, scopes = [], {}
        for resource, (variables, local) in self.resources.items():
            prefix = resource + "." if len(self.resources) > 1 else ""
            local_names = {key: self.declare(var, prefix + "GLOBAL." + key) for key, var in variables.items()}
            scopes[resource] = self.config_globals | variables, shared | local_names
            for task in local:
                for spec in task["programs"]:
                    spec["path"] = prefix + spec["path"]
            tasks.extend(local)
        tasks.sort(key=lambda t: (t.get("trigger") != "STARTUP", t["priority"]))
        interval = reduce(gcd, (t["period_ms"] for t in tasks))
        if interval > 65535:
            raise self.current.error("scan period must be 1..65535 ms")
        for index, task in enumerate(tasks):
            self.globals, self.global_names = scopes[task["resource"]]
            ticks = task["period_ms"] // interval
            first = self.units[task["programs"][0]["pou"]].name
            label = "$TASK." + (task["resource"] + "." if len(scopes) > 1 else "") + task["name"]
            trigger = task.get("trigger")
            if trigger in ("STARTUP", "SINGLE"):
                latch = self.declare(Variable(first, "BOOL"), label)
                signal = "TRUE"
                if trigger == "SINGLE":
                    signal = self.global_names.get(task["event"])
                    if self.types.get(signal) != "BOOL":
                        raise first.error("SINGLE requires a BOOL global")
                # Sample before the program can modify its trigger.
                self.output.extend(code(first, f"IF NOT {signal} THEN {latch} := FALSE; END_IF; "
                                          f"IF {signal} AND NOT {latch} THEN {latch} := TRUE;"))
            elif ticks > 1:
                count = self.declare(Variable(first, "DINT"), label)
                self.output.extend(code(first, f"IF {count} = 0 THEN {count} := {ticks};"))
            start = len(self.output)
            for spec in task["programs"]:
                self.run_frame(self.frame(self.units[spec["pou"]], spec["path"]), ())
            self.output[start:] = [replace(t, task=index) for t in self.output[start:]]
            if trigger in ("STARTUP", "SINGLE"):
                self.output.extend(code(first, "END_IF;"))
            elif ticks > 1:
                self.output.extend(code(first, f"END_IF; {count} := {count} - 1;"))
        root = tasks[0]["programs"][0].copy()
        root["path"] = root["path"].split(".")[-1]
        at = self.units[root["pou"]].name
        if not self.output:
            raise at.error("empty program")
        end = code(at, f"""END_PROGRAM CONFIGURATION CONFIG RESOURCE RES ON PLC
                     TASK TICK(INTERVAL := T#{interval}ms, PRIORITY := 0);
                     PROGRAM {root['path']} WITH TICK : {root['pou']}; END_RESOURCE END_CONFIGURATION""")
        front.tokens = iter(code(at, "PROGRAM " + root["pou"]) + self.decls + self.output + end + [self.current])
        front.current, front.following = next(front.tokens), next(front.tokens)
        front.values = self.values
        front.probes = self.debug_probes
        # Compare an FB output probe to call sites in the caller, not to the
        # line numbers of assignments in the FB definition (a different POU).
        front.probe_writes = {key: self.call_lines.get(path, [])
                              for key, path in self.probe_instances.items()}
        front.paths = self.paths
        self.schedule = tasks

    def metadata(self, info):
        self.values.metadata(info, self.paths)
        def external(key):
            base, dot, rest = key.partition(".")
            return self.paths.get(base, base) + dot + rest
        for field in ("symbols", "locations", "presets"):
            info[field] = {external(key): value for key, value in info[field].items()}
        for probe in info["probes"].values():
            if "symbol" in probe:
                probe["symbol"] = external(probe["symbol"])
        if self.constants:
            info["read_only"] = sorted(external(key) for key in self.constants)
        info["frames"] = self.frames
        info["instances"] = self.instances
        for i, task in enumerate(self.schedule):
            spans = [s for s in info["instructions"] if s.get("task") == i and s["end"] > s["start"]]
            if spans:
                task.update(start=spans[0]["start"], end=spans[-1]["end"])
        info["tasks"] = self.schedule


def internal(unit, at, kind, init=""):
    index = len(unit.variables)
    while f"_AUTOVAR{index}" in unit.variables:
        index += 1
    key = f"_AUTOVAR{index}"
    name = replace(at, text=key, generated=True)
    unit.variables[key] = Variable(name, kind, init=init)
    return key


def lower_il(unit, units):
    """Compile acyclic IL control flow. Split a conditional jump into two paths."""
    lines, labels = [], {}
    for token in unit.body:
        if not lines or token.line != lines[-1][0].line:
            lines.append([])
        lines[-1].append(token)
    for i, row in enumerate(lines):
        if len(row) >= 2 and row[1].text == ":":
            if row[0].text in labels:
                raise row[0].error("duplicate IL label")
            labels[row[0].text] = i
            del row[:2]
    binary = {"ADD": "+", "SUB": "-", "MUL": "*", "DIV": "/", "MOD": "MOD",
              "AND": "AND", "OR": "OR", "XOR": "XOR", "GT": ">", "GE": ">=",
              "EQ": "=", "NE": "<>", "LT": "<", "LE": "<="}
    output = []
    budget = 4096

    # A deferred expression can only survive across instructions that do not
    # modify its operands. Save the value before a conditional store or CAL.
    registers = {}

    def operand_type(tokens):
        if not tokens:
            return None
        name = tokens[0].text
        if name in ("TRUE", "FALSE"):
            return "BOOL"
        if "#" in name:
            prefix = name.partition("#")[0]
            return "TIME" if prefix == "T" else prefix if prefix in BANK else None
        if name[0].isdigit() and ("." in name or "E" in name):
            return "REAL"
        var = unit.variables.get(name)
        if not var:
            return None
        if len(tokens) == 3 and tokens[1].text == ".":
            port = tokens[2].text
            if var.kind in BLOCK:
                return {"ET": "TIME", "CV": "INT"}.get(port, "BOOL")
            if var.kind in units:
                var = units[var.kind].variables.get(port)
        return var.kind if var and var.kind in BANK else None

    def save(at, acc, kind):
        if kind not in BANK:
            raise at.error("cannot infer IL accumulator type")
        if kind not in registers:
            registers[kind] = internal(unit, at, kind)
        slot = registers[kind]
        if text(acc) != slot:
            output.extend(code(at, f"{slot} :=") + acc + code(at, ";"))
        return code(at, slot)

    def invert(at, tokens):
        return code(at, "NOT (") + tokens + code(at, ")")

    # A back edge to an LD starts a structured, budgeted loop. Crossing
    # edges and loops depending on an implicit incoming register are invalid.
    loops = {}
    for end, row in enumerate(lines):
        if row and row[0].text in ("JMP", "JMPC", "JMPCN"):
            target = labels.get(text(row[1:]), end+1)
            if target <= end:
                first = next((r for r in lines[target:end+1] if r), [])
                if not first or first[0].text not in ("LD", "LDN") or target in loops or any(
                        target <= k < end and lines[k] and lines[k][0].text in ("RET", "JMP", "JMPC", "JMPCN")
                        for k in range(target, end)):
                    raise row[0].error("unstructured backward IL jump")
                loops[target] = end

    def emit(i, acc, depth, kind=None):
        nonlocal budget
        while i < len(lines):
            if i in loops:
                output.extend(code(lines[loops[i]][0], "REPEAT"))
            row = lines[i]
            i += 1
            if not row:
                continue
            at = row[0]
            op, arg = at.text, text(row[1:])
            budget -= 1
            if budget < 0 or depth > 8 or len(text(acc)) > 8192:
                raise at.error("IL expansion limit exceeded")
            if op in ("LD", "LDN"):
                if not arg:
                    raise at.error("missing IL accumulator")
                # Preserve each operand and operator location even when the
                # backend spills a right-hand expression before the left.
                acc = code(at, arg if op == "LD" else f"NOT ({arg})")
                kind = operand_type(row[1:])
            elif op in ("RETC", "RETCN"):
                if not acc:
                    raise at.error("missing IL accumulator")
                condition = invert(at, acc) if op == "RETC" else acc
                output.extend(code(at, "IF") + condition + code(at, "THEN"))
                emit(i, code(at, "FALSE" if op == "RETC" else "TRUE"), depth+1, "BOOL")
                output.extend(code(at, "END_IF;"))
                return
            elif op in ("CAL", "CALC", "CALCN"):
                if op != "CAL" and not acc:
                    raise at.error("missing IL accumulator")
                if acc and not re.fullmatch(r"[+-]?\s*\d+", text(acc)):
                    acc = save(at, acc, kind)
                # IL library templates use positional arguments because IEC pin
                # names can be IL operators. The ST backend expects named pins.
                instance = unit.variables.get(row[1].text) if len(row) > 1 else None
                if instance and BLOCK.get(instance.kind) == "FW" and len(row) > 2 and row[2].text == "(":
                    parts, end = arguments(row, 2)
                    spec = FIRMWARE[instance.kind]
                    pins = list(spec["inputs"]) if "outputs" in spec else ["IN", "PT"]
                    if end == len(row) and len(parts) == len(pins) and not any(t.text == ":=" for t in row):
                        inputs = ", ".join(f"{key} := {text(part)}" for key, part in zip(pins, parts))
                        arg = f"{row[1].text}({inputs})"
                if op != "CAL":
                    output.extend(code(at, "IF") + (acc if op == "CALC" else invert(at, acc)) + code(at, "THEN"))
                output.extend(code(at, arg + ";"))
                if op != "CAL":
                    output.extend(code(at, "END_IF;"))
            elif op == "RET":
                return
            elif op in ("JMP", "JMPC", "JMPCN"):
                target = labels.get(arg, -1)
                if target < i:
                    if loops.get(target) != i-1:
                        raise at.error(f"unknown or backward IL jump {arg}")
                    if op != "JMP" and not acc:
                        raise at.error("missing IL accumulator")
                    done = code(at, "FALSE") if op == "JMP" else invert(at, acc) if op == "JMPC" else acc
                    output.extend(code(at, "UNTIL") + done + code(at, "END_REPEAT;"))
                    acc, kind = code(at, "FALSE" if op == "JMPC" else "TRUE"), "BOOL"
                    continue
                if op == "JMP":
                    i = target
                else:
                    if not acc:
                        raise at.error("missing IL accumulator")
                    condition = acc if op == "JMPC" else invert(at, acc)
                    output.extend(code(at, "IF") + condition + code(at, "THEN"))
                    emit(target, code(at, "TRUE" if op == "JMPC" else "FALSE"), depth+1, "BOOL")
                    output.extend(code(at, "ELSE"))
                    emit(i, code(at, "FALSE" if op == "JMPC" else "TRUE"), depth+1, "BOOL")
                    output.extend(code(at, "END_IF;"))
                    return
            elif not acc:
                raise at.error("missing IL accumulator")
            elif op in ("ST", "STN"):
                value = acc if op == "ST" else invert(at, acc)
                output.extend(code(at, f"{arg} :=") + value + code(at, ";"))
                acc = code(at, arg if op == "ST" else f"NOT ({arg})")
                if arg in unit.variables:
                    kind = unit.variables[arg].kind
            elif op in ("S", "R"):
                acc = save(at, acc, "BOOL")
                output.extend(code(at, f"IF {text(acc)} THEN {arg} := {'TRUE' if op == 'S' else 'FALSE'}; END_IF;"))
            elif op == "NOT":
                acc = invert(at, acc)
            elif op in binary or op in ("ANDN", "ORN", "XORN"):
                if op.endswith("N"):
                    op, arg = op[:-1], f"NOT ({arg})"
                if op in ("GT", "GE", "EQ", "NE", "LT", "LE"):
                    kind = "BOOL"
                elif not kind:
                    kind = operand_type(row[1:])
                acc = code(at, "(") + acc + code(at, f") {binary[op]} ({arg})")
            else:
                raise at.error(f"unsupported IL operation {op}")
    emit(0, [], 0)
    return output


def lower_sfc(unit, depth=0):
    """Resolve transitions on a snapshot. A step can be consumed only once."""
    if depth > 6:
        raise unit.name.error("SFC macro step nesting limit exceeded")
    steps, actions, transitions = {}, {}, []
    step_tokens = {}
    body, i = unit.body, 0

    def take(word=None):
        nonlocal i
        if i == len(body) or (word and body[i].text != word):
            raise (body[i] if i < len(body) else unit.name).error(f"expected {word or 'SFC token'}")
        i += 1
        return body[i-1]

    def accept(word):
        return i < len(body) and body[i].text == word and take()

    def names():
        if not accept("("):
            return [take().text]
        result = [take().text]
        while accept(","):
            result.append(take().text)
        take(")")
        return result

    while i < len(body):
        at = take()
        if at.text in ("STEP", "INITIAL_STEP"):
            name = take().text
            take(":")
            if name in steps:
                raise at.error("duplicate SFC step")
            initial = at.text == "INITIAL_STEP"
            calls = []
            step_tokens[name] = at
            steps[name] = (internal(unit, at, "BOOL", "TRUE" if initial else ""),
                           internal(unit, at, "BOOL"), internal(unit, at, "BOOL"), calls)
            while not accept("END_STEP"):
                action = take()
                take("(")
                qualifier = take().text
                delay = take() if accept(",") else None
                take(")")
                take(";")
                calls.append((action, qualifier, delay))
        elif at.text == "TRANSITION":
            priority = 0
            if accept("("):
                take("PRIORITY")
                take(":=")
                number = take()
                if not number.text.isdigit():
                    raise number.error("invalid SFC priority")
                priority = int(number.text)
                take(")")
            take("FROM")
            sources = names()
            take("TO")
            targets = names()
            take(":=")
            expr = []
            while not accept(";"):
                expr.append(take())
            take("END_TRANSITION")
            transitions.append((priority, at, sources, targets, expr))
        elif at.text == "ACTION":
            action = take()
            take(":")
            if action.text in actions:
                raise action.error("duplicate SFC action")
            seq, nesting = [], 0
            while True:
                item = take()
                if item.text == "END_ACTION" and not nesting:
                    break
                nesting += (item.text == "ACTION") - (item.text == "END_ACTION")
                seq.append(item)
            actions[action.text] = seq
        else:
            raise at.error(f"unsupported SFC construct {at.text}")

    result = []
    for name, (active, available, enter, calls) in steps.items():
        result.extend(code(step_tokens[name], f"{available} := {active}; {enter} := FALSE;"))
    for _, at, sources, targets, condition in sorted(transitions, key=lambda tr: tr[0]):
        if any(key not in steps for key in sources + targets):
            raise at.error("unknown SFC step")
        test = " AND ".join(steps[key][1] for key in sources)
        result.extend(code(at, f"IF {test} THEN IF (") + condition + code(at, ") THEN"))
        for key in sources:
            result.extend(code(at, f"{steps[key][1]} := FALSE;"))
        for key in targets:
            result.extend(code(at, f"{steps[key][2]} := TRUE;"))
        result.extend(code(at, "END_IF; END_IF;"))

    # Coalesce parallel requests so an action runs at most once each scan.
    requests = {}
    for name, (active, available, enter, calls) in steps.items():
        # Activation is relative to the previous step state. INITIAL_STEP
        # already has X=TRUE before scan zero, so it has no initial P pulse.
        previous = None
        if any(q in ("P", "P1", "P0") for _, q, _ in calls):
            previous = internal(unit, unit.name, "BOOL")
            result.extend(code(step_tokens[name], f"{previous} := {active};"))
        result.extend(code(step_tokens[name], f"{active} := {available} OR {enter};"))
        for action, qual, delay in calls:
            guard = active
            if qual in ("D", "L"):
                if not delay:
                    raise action.error("missing SFC action duration")
                duration(delay)
                timer = internal(unit, action, "TON")
                result.extend(code(action, f"{timer}(IN := {active}, PT := {delay.text});"))
                guard = f"{timer}.Q" if qual == "D" else f"({active} AND NOT {timer}.Q)"
            elif qual in ("P", "P1", "P0"):
                guard = (f"({previous} AND NOT {active})" if qual == "P0"
                         else f"({active} AND NOT {previous})")
            elif qual not in ("N", "S", "R") or delay:
                raise action.error(f"unsupported SFC action qualifier {qual}")
            requests.setdefault(action.text, []).append((action, qual, guard))
    enabled = {}
    for name, calls in requests.items():
        at = calls[0][0]
        normal = [g for _, q, g in calls if q not in ("S", "R")]
        stored = any(q in ("S", "R") for _, q, _ in calls)
        if name not in actions and name not in unit.variables:
            raise at.error(f"unknown SFC action {name}")
        if stored:
            state = internal(unit, at, "BOOL") if name in actions or normal else name
            for mode, value in (("S", "TRUE"), ("R", "FALSE")):
                for token, q, guard in calls:
                    if q == mode:
                        result.extend(code(token, f"IF {guard} THEN {state} := {value}; END_IF;"))
            if state != name:
                normal.append(state)
        if normal:
            expr = " OR ".join(normal)
            if name in actions:
                enabled[name] = (at, expr)
            else:
                result.extend(code(at, f"{name} := {expr};"))
    # Process all step associations before executing action bodies in their
    # declaration order. Actions can read or write other actions' variables.
    for name, body in actions.items():
        if name in enabled:
            at, expr = enabled[name]
            if body and body[0].text in ("STEP", "INITIAL_STEP"):
                # Each nested chart owns independent state. Re-enter through
                # its initial steps after its parent has become inactive.
                before = set(unit.variables)
                body = lower_sfc(replace(unit, body=body), depth+1)
                reset = code(at, "ELSE")
                for key, var in unit.variables.items():
                    if key not in before and var.kind == "BOOL":
                        reset.extend(code(at, f"{key} := {var.init or 'FALSE'};"))
                body += reset
            result.extend(code(at, f"IF {expr} THEN") + body + code(at, "END_IF;"))
    return result
