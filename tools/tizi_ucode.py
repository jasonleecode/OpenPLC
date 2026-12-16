#!/usr/bin/env python3
"""Compile the IEC program subset emitted by TiZi to a UCODE resource."""
import argparse
from tizi_ir import Expr, Statement, Token, check, graph_ir, optimize as optimize_ir
import hashlib
import json
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory

from tizi_resource import (Assembler, FIRMWARE, bank_name, capacity, BANKS, BIT_BANKS, BIT_OPS, CONVERSIONS, CRC_BYTES, EXT_INTS, INTEGERS, UNSIGNED, MAX_IMAGE, MAX_STATE, LEGACY_IMAGE, LEGACY_STATE,
                           LEGACY_GROUPS, HIGH_MASK_BYTES, WIDE_MASK_BYTES, WIDE_TYPES, REAL_MATH, SHIFT_OPS, SHIFT_TYPES, SLOT_BYTES, real_bytes)

TOKEN = re.compile(r'"(?:\$[^\n]|[^"$\n])*"|'
                   r"'(?:\$[^\n]|[^'$\n])*'|"
                   r"(?:DT|DATE_AND_TIME)#\d{4}-\d{1,2}-\d{1,2}-\d{1,2}:\d{1,2}:\d{1,2}(?:\.\d+)?|"
                   r"(?:TOD|TIME_OF_DAY)#\d{1,2}:\d{1,2}:\d{1,2}(?:\.\d+)?|(?:DATE|D)#\d{4}-\d{1,2}-\d{1,2}|"
                   r"\s+|\(\*.*?\*\)|//[^\n]*|(?:T|TIME)#[0-9]+(?:MS|S|M|H)\b|"
                   r"(?:L?REAL#[+-]?[0-9]+(?:\.[0-9]+)?(?:E[+-]?[0-9]+)?|"
                   r"[0-9]+\.[0-9]+(?:E[+-]?[0-9]+)?|[0-9]+E[+-]?[0-9]+)\b|"
                   r"(?:(?:BYTE|[DL]?WORD)#)?(?:2|8|16)#[A-Z0-9_]+\b|(?:BYTE|[DL]?WORD)#[0-9_]+\b|"
                   r"[A-Z_][A-Z_0-9]*#[A-Z_][A-Z_0-9]*|U?[SDL]?INT#(?:(?:2|8|16)#[A-Z0-9_]+|[+-]?[0-9_]+)\b|%[A-Z]+[0-9]+(?:\.[0-9]+)*|[A-Z_][A-Z_0-9]*|[0-9]+|"
                   r":=|=>|<>|<=|>=|.", re.I | re.S | re.ASCII)
BANK = {"BOOL": "M", "INT": "W", "DINT": "D", "TIME": "MS", "REAL": "F", **BIT_BANKS, **EXT_INTS, **WIDE_TYPES}
LITERAL_TARGETS = (*INTEGERS, "REAL", "LREAL", *BIT_BANKS)
COUNTER_INPUTS = {"CTU": ("CU", "R"), "CTD": ("CD", "LD"), "CTUD": ("CU", "CD", "R", "LD")}
# The first input is combined with the previous Q1, then the dominant input.
BISTABLE_INPUTS = {"SR": ("R", "S1"), "RS": ("S", "R1")}
BLOCK = {"TON": "T", "TOF": "T", "TP": "T", "R_TRIG": "E", "F_TRIG": "E",
         **dict.fromkeys(COUNTER_INPUTS, "C"), **dict.fromkeys(BISTABLE_INPUTS, "M"),
         **dict.fromkeys(FIRMWARE, "FW")}
ARITHMETIC = ("ADD", "SUB", "MUL", "DIV", "MOD")
COMPARISONS = ("EQ", "NE", "GT", "GE", "LT", "LE")
FUNCTION_INPUTS = {**dict.fromkeys((*CONVERSIONS, *REAL_MATH), ("IN",)), "TRUNC": ("IN",),
                   **dict.fromkeys(SHIFT_OPS, ("IN", "N")),
                   **dict.fromkeys((*ARITHMETIC, *COMPARISONS), ("IN1", "IN2")), "MUX": (), "ABS": ("IN",), "SEL": ("G", "IN0", "IN1"),
                   "LIMIT": ("MN", "IN", "MX"), "MIN": (), "MAX": ()}
BINARY = {"OR": (1, "OR"), "XOR": (2, "XOR"), "AND": (3, "AND"),
          "=": (4, "EQ"), "<>": (4, "NE"), "<": (5, "LT"), "<=": (5, "LE"),
          ">": (5, "GT"), ">=": (5, "GE"), "+": (6, "ADD"), "-": (6, "SUB"),
          "*": (7, "MUL"), "/": (7, "DIV"), "MOD": (7, "MOD")}


def tokenize(source, probes):
    line, column, node = 1, 1, -1
    generated = False
    for match in TOKEN.finditer(source):
        value = match[0]
        if value.startswith("(*"):
            if value == "(* TIZI_TEMP *)":
                generated = True
            mark = re.fullmatch(r"\(\* TIZI_LD (-?[0-9]+) \*\)", value)
            if mark:
                node = int(mark[1])
            probe = re.fullmatch(r"\(\* TIZI_PROBE (TIZI_DEBUG_\w+) (.+) \*\)", value)
            if probe:
                probes.append((line, probe[1], probe[2].upper()))
        elif not value.isspace() and not value.startswith("//"):
            if value.upper() in ("END_PROGRAM", "END_FUNCTION_BLOCK", "END_FUNCTION"):
                node = -1
            yield Token(value if value.startswith(("'", '"')) else value.upper(), line, column, node, generated)
            generated = False
        line += value.count("\n")
        column = len(value) - value.rfind("\n") if "\n" in value else column + len(value)
    yield Token("<EOF>", line, column, -1)


def boolean_ports(kind):
    if "outputs" in FIRMWARE.get(kind, {}):
        return tuple("." + key for key in FIRMWARE[kind]["outputs"])
    if kind in BISTABLE_INPUTS:
        return (".Q1",)
    if kind == "CTUD":
        return (".QU", ".QD")
    return (".Q",)


def duration(token):
    m = re.fullmatch(r"(?:T|TIME)#([0-9]{1,10})(MS|S|M|H)", token.text)
    if not m:
        raise token.error("expected a literal whole-millisecond duration")
    ms = int(m[1]) * {"MS": 1, "S": 1000, "M": 60000, "H": 3600000}[m[2]]
    if ms > 2147483647:
        raise token.error("duration exceeds TIME range")
    return ms


def bit_literal(token, expected=None):
    text = token.text
    kind, sep, digits = text.partition("#")
    if kind in BIT_BANKS and sep:
        if expected and kind != expected:
            raise token.error(f"expected {expected}, got {kind}")
        expected, text = kind, digits
    prefix, sep, digits = text.partition("#")
    base = {"2": 2, "8": 8, "16": 16}.get(prefix) if sep else 10
    if not sep:
        digits = prefix
    if not base or not re.fullmatch(r"[0-9A-F](?:_?[0-9A-F])*", digits):
        raise token.error("invalid bit string literal")
    try:
        value = int(digits, base)
    except ValueError:
        raise token.error(f"invalid base {base} literal") from None
    width = SLOT_BYTES[BIT_BANKS[expected]] if expected else 8
    if value >= 1 << (8 * width):
        raise token.error(f"{expected or 'bit string'} literal out of range")
    return expected, value


def integer_literal(token, kind):
    text = token.text.removeprefix(kind + "#")
    if re.fullmatch(r"(?:2|8|16)#[0-9A-F_]+", text):
        _, value = bit_literal(Token(text, token.line, token.column, token.node))
    elif re.fullmatch(r"[+-]?[0-9](?:_?[0-9]){0,19}", text):
        value = int(text)
    else:
        raise token.error(f"expected {kind} initializer")
    return value


def untyped_real(expr):
    return expr.kind == "REAL" and expr.op.startswith("REAL:") and not expr.token.text.startswith("REAL#")


class Frontend:
    """Typed expressions and scan-ordered instructions, independent of byte encoding."""
    def __init__(self, source):
        self.probes = []
        self.probe_writes = {}
        self.paths = {}
        self.tokens = tokenize(source, self.probes)
        self.current = next(self.tokens)
        self.following = next(self.tokens, None)
        self.symbols = {}
        self.presets = {}
        self.down_edges = {}
        self.locations = {}
        self.addresses = {}
        self.occupied = {}
        self.initial = 0
        self.slot_initial = {}
        self.retained = set()
        self.used = set()
        # Unlike the live set, keep scratch addresses after release. The VM
        # reserves each physical slot once, however many times it is reused.
        self.roles = {}
        self.ir = []
        self.values = None

    def take(self, expected=None):
        t = self.current
        if t.text == "<EOF>" or (expected and t.text != expected):
            raise t.error(f"expected {expected or 'token'}, got {t.text}")
        self.current, self.following = self.following, next(self.tokens, None)
        return t

    def accept(self, word):
        if self.current.text != word:
            return False
        self.take()
        return True

    def name(self):
        t = self.take()
        if not re.fullmatch("[A-Z_][A-Z_0-9]*", t.text):
            raise t.error("expected identifier")
        return t

    def allocate(self, bank, token, role="instances"):
        for i in range(capacity(bank)):
            addr = bank + str(i)
            if addr not in self.used:
                self.used.add(addr)
                self.locations.setdefault(addr, token)
                self.roles[addr] = role
                return addr
        owners = [self.roles.get(bank + str(i), "variables") for i in range(capacity(bank))]
        detail = ", ".join(f"{name} {owners.count(name)}" for name in sorted(set(owners)))
        raise token.error(f"{bank} slot capacity exceeded ({capacity(bank)}), need {role} slot ({detail})")

    def locate(self, name, kind, location):
        # Reserve logical bits independently of the compact VM slots. Keep
        # the original byte-zero BOOL mapping stable, even for unused pins.
        m = re.fullmatch(r"%([IQM])([XBWD])([0-9]{1,5})(?:\.([0-7]))?", location.text)
        if (not m or kind != {"X": "BOOL", "B": "BYTE", "W": "WORD", "D": "DWORD"}[m[2]]
                or (kind == "BOOL") != bool(m[4])
                or (m[1] != "M" and (kind != "BOOL" or int(m[3]) != 0))):
            raise location.error(f"unsupported AT address {location.text} for {kind}")
        byte = int(m[3])
        width = 1 if kind == "BOOL" else 8 * SLOT_BYTES[BANK[kind]]
        start = byte * 8 + int(m[4] or 0)
        if start + width > 65536 * 8:
            raise location.error(f"AT address out of range: {location.text}")
        for bit in range(start, start + width):
            key = (m[1], bit)
            if key in self.occupied:
                owner, other = self.occupied[key]
                reason = "duplicate address" if other.text == location.text else "overlapping address"
                raise location.error(f"{reason} {location.text} for {name.text} conflicts with "
                                     f"{owner} AT {other.text} on line {other.line}")
            self.occupied[key] = (name.text, location)
        self.addresses[name.text] = location.text
        if kind == "BOOL" and byte == 0:
            addr = m[1] + m[4]
            self.used.add(addr)
            self.locations[addr] = location
            self.roles[addr] = "variables"
            return addr
        return ""

    def declarations(self):
        pending = []
        while self.accept("VAR"):
            retain = self.accept("RETAIN")
            if not retain:
                self.accept("NON_RETAIN")
            while not self.accept("END_VAR"):
                name = self.name()
                location = self.take() if self.accept("AT") else None
                self.take(":")
                kind = self.name().text
                init = self.take() if self.accept(":=") else None
                if init and kind in ("REAL", "LREAL", *INTEGERS) and init.text in ("+", "-"):
                    init = Token(init.text + self.take().text, init.line, init.column, init.node)
                self.take(";")
                if kind not in BANK and kind not in BLOCK:
                    raise name.error(f"unsupported type {kind}")
                addr = self.locate(name, kind, location) if location else ""
                if retain:
                    if kind in BLOCK or (location and not location.text.startswith("%M")):
                        raise name.error("RETAIN requires an internal scalar variable")
                    self.retained.add(name.text)
                pending.append((name, kind, addr, init))
        # Reserve explicit AT locations before assigning any unlocated variable.
        # The v9 retain masks and the timer ET binding encode the first eight slots.
        if sum(BLOCK.get(kind) == "T" or kind == "TIME" for _, kind, _, _ in pending) > 8:
            pending.sort(key=lambda item: BLOCK.get(item[1]) != "T")
        if self.retained:
            # Preserve old slot layouts when all selected slots already fit.
            for bank in set(BANK.values()):
                positions = [i for i, (_, kind, addr, _) in enumerate(pending)
                             if BANK.get(kind) == bank and not addr]
                if len(positions) > 8 and any(pending[i][0].text in self.retained for i in positions[8:]):
                    ordered = sorted((pending[i] for i in positions), key=lambda var: var[0].text not in self.retained)
                    for i, entry in zip(positions, ordered):
                        pending[i] = entry
        for name, kind, addr, init in pending:
            if name.text in self.symbols:
                raise name.error(f"duplicate variable {name.text}")
            if kind in BLOCK:
                # Private extension state is allocated once at its first call.
                addr = name.text if kind in FIRMWARE else self.allocate(BLOCK[kind], name)
                for port in boolean_ports(kind):
                    # The bistable's only state is its output bit.
                    scalar = FIRMWARE.get(kind, {}).get("outputs", {}).get(port[1:], "BOOL")
                    output = addr if kind in BISTABLE_INPUTS else self.allocate(BANK[scalar], name)
                    self.symbols[name.text + port] = (scalar, output)
                if BLOCK[kind] == "T":
                    self.symbols[name.text + ".ET"] = ("TIME", self.allocate("MS", name))
                if kind in COUNTER_INPUTS:
                    self.symbols[name.text + ".CV"] = ("INT", "CV" + addr[1:])
                if kind == "CTUD":
                    self.down_edges[addr] = self.allocate("E", name)
            if not addr:
                addr = self.allocate(BANK[kind], name, "graph" if name.generated else "variables")
            self.symbols[name.text] = (kind, addr)
            if init:
                if kind == "BOOL" and addr.startswith("M") and init.text in ("TRUE", "FALSE"):
                    if init.text == "TRUE":
                        self.initial |= 1 << int(addr[1:])
                elif kind in BIT_BANKS:
                    _, value = bit_literal(init, kind)
                    self.slot_initial[addr] = value.to_bytes(SLOT_BYTES[BANK[kind]], "little")
                elif kind in ("REAL", "LREAL"):
                    try:
                        self.slot_initial[addr] = real_bytes(init.text.removeprefix(kind + "#"), kind)
                    except ValueError as exc:
                        raise init.error(str(exc)) from None
                elif kind in (*INTEGERS, "TIME"):
                    if kind == "TIME":
                        value = duration(init)
                    else:
                        value = integer_literal(init, kind)
                    if value:
                        try:
                            self.slot_initial[addr] = value.to_bytes(SLOT_BYTES[BANK[kind]], "little", signed=kind not in UNSIGNED)
                        except OverflowError:
                            raise init.error(f"{kind} initializer out of range") from None
                else:
                    raise init.error(f"unsupported initializer for {name.text}")

    def variable(self, token, suffix=""):
        name = token.text + suffix
        if name not in self.symbols:
            raise token.error(f"unknown variable or unsupported port {name}")
        return self.symbols[name]

    def function(self, token):
        op = token.text
        calendar_ops = {"LEN": ("INT", ("IN",)), "CONCAT_DATE_TOD": ("DT", ("IN1", "IN2")),
                        "DT_TO_DATE": ("DATE", ("IN",)), "DT_TO_TOD": ("TOD", ("IN",))}
        for name, pins in {"LEFT": "IN L", "RIGHT": "IN L", "MID": "IN L P", "DELETE": "IN L P",
                           "REPLACE": "IN1 IN2 L P", "INSERT": "IN1 IN2 P", "FIND": "IN1 IN2"}.items():
            calendar_ops[name] = ("INT" if name == "FIND" else "STRING", tuple(pins.split()))
        calendar_ops["RTC"] = ("DT", ())
        if op not in FUNCTION_INPUTS and op not in BIT_OPS and op not in calendar_ops and op != "CONCAT":
            raise token.error(f"unsupported function {op}")
        named, positional = {}, []
        if not self.accept(")"):
            while True:
                if self.following and self.following.text == ":=":
                    pin = self.name()
                    if pin.text in named:
                        raise pin.error(f"duplicate {op} input {pin.text}")
                    self.take(":=")
                    named[pin.text] = self.expression()
                else:
                    positional.append(self.expression())
                if named and positional:
                    raise token.error(f"{op} cannot mix named and positional inputs")
                if not self.accept(","):
                    break
            self.take(")")
        count = len(named or positional)
        pins = FUNCTION_INPUTS.get(op, ())
        if op in calendar_ops:
            pins = calendar_ops[op][1]
        elif op == "MUX":
            if not 2 <= count <= 256:
                raise token.error("MUX requires K and 1..255 inputs")
            pins = ("K",) + tuple(f"IN{i}" for i in range(count - 1))
        elif op in ("MIN", "MAX", "ADD", "MUL", "CONCAT", *BIT_OPS):
            if count < 2:
                raise token.error(f"{op} requires at least two inputs")
            pins = tuple(f"IN{i+1}" for i in range(count))
        if count != len(pins) or (named and set(named) != set(pins)):
            raise token.error(f"{op} requires {', '.join(pins)}")
        args = tuple(named[key] for key in pins) if named else tuple(positional)
        if op in calendar_ops:
            result = calendar_ops[op][0]
            if result == "STRING" and args[0].kind == "WSTRING":
                result = "WSTRING"
            return Expr(token, result, op, args)
        if op == "CONCAT":
            return Expr(token, args[0].kind if args[0].kind == "WSTRING" else "STRING", op, args)
        if op in SHIFT_OPS:
            value, count = args
            if value.kind not in (*SHIFT_TYPES, "INTEGER"):
                raise value.token.error(f"{op} requires BOOL or a bit string for IN")
            if count.kind not in ("INTEGER", "INT", "DINT"):
                raise count.token.error(f"{op} requires INT or DINT for N")
            if not count.args and (count.kind == "INTEGER" or ":" in count.op):
                n = int(count.op.split(":")[-1])
                if n < 0:
                    raise count.token.error(f"{op} shift count N={n} must be non-negative")
                if count.kind == "INTEGER" and n > 32767:
                    count = Expr(count.token, "DINT", f"DINT:{n}")
            return Expr(token, value.kind, op, (value, count))
        if op in REAL_MATH:
            return Expr(token, "LREAL" if args[0].kind == "LREAL" else "REAL", op, args)
        if op in CONVERSIONS or op == "TRUNC":
            kind = "INTEGER" if op == "TRUNC" else CONVERSIONS[op][2]
            return Expr(token, kind, op, args)
        if op == "SEL" and args[0].kind != "BOOL":
            raise args[0].token.error("SEL requires BOOL for G")
        if op == "MUX":
            index = args[0]
            if index.kind not in ("INTEGER", "INT", "DINT"):
                raise index.token.error("MUX requires INT or DINT for K")
            if not index.args and (index.kind == "INTEGER" or ":" in index.op):
                k = int(index.op.split(":")[-1])
                if not 0 <= k < count - 1:
                    raise index.token.error(f"MUX index K={k} outside 0..{count-2}")
        values = args[1:] if op in ("SEL", "MUX") else args
        kind = next((v.kind for v in values if v.kind != "INTEGER"), "INTEGER")
        if any(v.kind == "LREAL" for v in values) and all(v.kind in ("INTEGER", "LREAL") or untyped_real(v) for v in values):
            kind = "LREAL"
        if op in BIT_OPS and kind not in ("BOOL", "INTEGER", *BIT_BANKS):
            raise token.error(f"{op} requires BOOL or bit strings")
        if op == "ABS" and kind not in ("INTEGER", *INTEGERS, "REAL", "LREAL"):
            raise token.error("ABS requires an integer or REAL")
        for value in values:
            if kind == "LREAL" and untyped_real(value):
                continue
            if value.kind != kind and not (value.kind == "INTEGER" and kind in LITERAL_TARGETS):
                raise value.token.error(f"{op} expected {kind}, got {value.kind}")
        if op in COMPARISONS:
            return Expr(token, "BOOL", op, args)
        if op in BIT_OPS or op in ARITHMETIC:
            # LD emits extensible functions with named inputs. Lower them to
            # the same left-associative operations as ST infix expressions.
            result = args[0]
            for value in args[1:]:
                result = Expr(token, kind, op, (result, value))
            return result
        return Expr(token, kind, op, args)

    def expression(self, minimum=1):
        t = self.take()
        if t.text == "(":
            left = self.expression()
            self.take(")")
        elif t.text == "NOT":
            if self.accept("("):
                if self.current.text == "IN" and self.following.text == ":=":
                    self.take("IN")
                    self.take(":=")
                arg = self.expression()
                self.take(")")
            else:
                arg = self.expression(8)
            if arg.kind not in ("BOOL", "INTEGER", *BIT_BANKS):
                raise t.error("NOT requires BOOL or a bit string")
            left = Expr(t, arg.kind, "NOT", (arg,))
        elif t.text in ("TRUE", "FALSE"):
            left = Expr(t, "BOOL", t.text)
        elif "#" in t.text and t.text.partition("#")[0] in INTEGERS:
            kind = t.text.partition("#")[0]
            left = Expr(t, kind, f"{kind}:{integer_literal(t, kind)}")
        elif "#" in t.text and t.text.partition("#")[0] in (*BIT_BANKS, "2", "8", "16"):
            kind, value = bit_literal(t)
            left = Expr(t, kind or "INTEGER", f"{kind}:{value}" if kind else str(value))
        elif t.text.startswith("LREAL#"):
            left = Expr(t, "LREAL", "LREAL:" + t.text[6:])
        elif t.text.startswith("REAL#") or (t.text[0].isdigit() and not t.text.isdigit()):
            left = Expr(t, "REAL", "REAL:" + t.text.split("#")[-1])
        elif self.values and t.text not in self.symbols and (literal := self.values.literal(t)) is not None:
            left = literal
        elif "#" in t.text:
            left = Expr(t, "TIME", f"TIME:{duration(t)}")
        elif t.text in ("-", "+") and not self.current.text.isdigit():
            value = self.expression(8)
            if value.kind in ("REAL", "LREAL") and value.op.startswith(value.kind + ":") and t.text == "-":
                literal = value.op.split(":")[1]
                signed = literal[1:] if literal.startswith("-") else "-" + literal.lstrip("+")
                left = Expr(t, value.kind, value.kind + ":" + signed)
            elif value.kind in ("REAL", "LREAL"):
                left = value if t.text == "+" else Expr(t, value.kind, "NEG_" + value.kind, (value,))
            elif value.kind not in ("INTEGER", *INTEGERS):
                raise t.error("unary sign requires a number")
            else:
                left = value if t.text == "+" else Expr(t, value.kind, "SUB", (Expr(t, "INTEGER", "0"), value))
        elif t.text.isdigit() or t.text in ("-", "+"):
            number = t.text if t.text.isdigit() else (t.text + self.take().text).lstrip("+")
            if not re.fullmatch("-?[0-9]{1,20}", number):
                raise t.error("expected integer literal")
            left = Expr(t, "INTEGER", number)
        elif self.accept("("):
            left = self.function(t)
        else:
            kind, addr = self.variable(t, "." + self.name().text if self.accept(".") else "")
            if kind not in BANK:
                raise t.error("read a function block output such as .Q")
            if self.values and t.text in self.values.kinds:
                logical = self.values.kinds[t.text]
                kind = logical.split("[")[0] if logical in self.values.strings else logical
            left = Expr(t, kind, addr)
        while self.current.text in BINARY:
            precedence, op = BINARY[self.current.text]
            if precedence < minimum:
                break
            operator = self.take()
            right = self.expression(precedence + 1)
            kind = right.kind if left.kind == "INTEGER" or (right.kind == "LREAL" and untyped_real(left)) else left.kind
            if op == "SUB" and left.kind == right.kind and kind in ("DATE", "DT", "TOD"):
                kind = "TIME"
            if 4 <= precedence <= 5:
                kind = "BOOL"
            elif op in BIT_OPS and kind not in ("BOOL", "INTEGER", *BIT_BANKS):
                raise operator.error(f"{op} requires BOOL or bit strings")
            left = Expr(operator, kind, op, (left, right))
        return left

    def statement(self):
        # Internal markers cannot be spelled by a source identifier.
        if self.current.text in ("@LOOP", "@END_LOOP", "@BREAK_IF", "@CHECK_STEP"):
            t = self.take()
            value = self.expression() if t.text in ("@BREAK_IF", "@CHECK_STEP") else None
            self.take(";")
            self.ir.append(Statement(t, t.text[1:], value))
            return
        t = self.name()
        if t.text in ("WHILE", "REPEAT", "FOR", "CASE", "ELSIF", "RETURN", "EXIT"):
            raise t.error(f"unsupported ST statement {t.text}")
        if t.text in ("ELSE", "END_IF"):
            self.ir.append(Statement(t, t.text, None))
            if t.text == "END_IF":
                self.take(";")
            return
        if t.text == "IF":
            test = self.expression()
            self.take("THEN")
            self.ir.append(Statement(t, "IF", test))
            return
        kind, addr = self.variable(t)
        if kind in BLOCK:
            self.take("(")
            args = {}
            while True:
                key = self.name()
                if key.text in args:
                    raise key.error("duplicate block input")
                self.take(":=")
                args[key.text] = self.expression()
                if not self.accept(","):
                    break
            self.take(")")
            preset = ""
            controls = ()
            if "outputs" in FIRMWARE.get(kind, {}):
                pins = FIRMWARE[kind]["inputs"]
                if set(pins) != set(args):
                    raise t.error(f"{kind} requires {', '.join(pins)}")
                signal, *controls = (args[key] for key in pins)
                controls = tuple(controls)
            elif BLOCK[kind] in ("T", "FW"):
                if set(args) != {"IN", "PT"} or not args["PT"].op.startswith("TIME:"):
                    raise t.error(f"{kind} requires IN and literal PT")
                preset = args["PT"].op.split(":")[1]
                signal = args["IN"]
                self.presets[t.text + ".PT"] = ("TIME", int(preset))
            elif kind in BISTABLE_INPUTS:
                first, dominant = BISTABLE_INPUTS[kind]
                if set(args) != {first, dominant}:
                    raise t.error(f"{kind} requires {first}, {dominant}")
                signal = args[first]
                controls = (args[dominant],)
            elif kind in COUNTER_INPUTS:
                clock, *others = COUNTER_INPUTS[kind]
                if set(args) != {clock, *others, "PV"}:
                    raise t.error(f"{kind} requires {', '.join(COUNTER_INPUTS[kind])}, PV")
                pv = args["PV"]
                if pv.kind != "INTEGER" or pv.args or not 0 <= int(pv.op) <= 32767:
                    raise pv.token.error("PV must be an integer literal in 0..32767")
                preset = str(int(pv.op))
                self.presets[t.text + ".PV"] = ("INT", int(preset))
                signal = args[clock]
                controls = tuple(args[key] for key in others)
            else:
                if set(args) != {"CLK"}:
                    raise t.error(f"{kind} requires CLK")
                signal = args["CLK"]
            self.ir.append(Statement(t, kind, signal, addr, preset, controls))
        else:
            if addr.startswith("I"):
                raise t.error("inputs are read-only")
            self.take(":=")
            self.ir.append(Statement(t, "ST", self.expression(), addr))
        self.take(";")

    def parse(self):
        self.take("PROGRAM")
        self.program = self.name().text
        self.declarations()
        while not self.accept("END_PROGRAM"):
            self.statement()
        # One cyclic task. Do not silently drop additional programs or tasks.
        self.take("CONFIGURATION")
        self.name()
        self.take("RESOURCE")
        self.resource = self.name().text
        self.take("ON")
        self.take("PLC")
        self.take("TASK")
        task = self.name()
        self.task = task.text
        for word in ("(", "INTERVAL", ":="):
            self.take(word)
        self.period = duration(self.take())
        if not 1 <= self.period <= 65535:
            raise task.error("scan period must be 1..65535 ms")
        for word in (",", "PRIORITY", ":="):
            self.take(word)
        priority = self.take().text
        if not priority.isdigit() or int(priority) > 65535:
            raise task.error("invalid priority")
        for word in (")", ";", "PROGRAM"):
            self.take(word)
        self.instance = self.name().text
        for word in ("WITH", task.text, ":", self.program, ";", "END_RESOURCE", "END_CONFIGURATION"):
            self.take(word)
        if self.current.text != "<EOF>":
            raise self.current.error("only one configuration is supported")


class Backend:
    def __init__(self, frontend, project, firmware, optimize=False):
        self.optimize = optimize
        self.src = frontend
        self.firmware = firmware
        self.il_origin = None
        self.asm = Assembler()
        self.asm.slot_initial = frontend.slot_initial
        self.retain_bytes = 0
        extended = {addr for addr in frontend.slot_initial if bank_name(addr) in ("W", "D", "MS")}
        if frontend.retained:
            entries = []
            for name in sorted(frontend.retained):
                kind, addr = frontend.symbols[name]
                extended.add(addr)
                logical = frontend.values.kinds.get(name) if frontend.values else None
                identity = [logical, frontend.values.enums.get(logical)] if logical else kind
                entries.append([frontend.paths.get(name, name), identity, addr, frontend.addresses.get(name, "")])
                bank = bank_name(addr)
                index = int(addr[len(bank):])
                group = ("M", *BANKS).index(bank)
                if group >= LEGACY_GROUPS:
                    self.asm.require_version(15)
                    self.asm.extra_masks.extend(bytes(WIDE_MASK_BYTES - len(self.asm.extra_masks)))
                    self.asm.extra_masks[HIGH_MASK_BYTES + (group - LEGACY_GROUPS)*32 + index//8] |= 1 << (index & 7)
                elif index >= 8:
                    if not self.asm.extra_masks:
                        self.asm.extra_masks = bytearray(HIGH_MASK_BYTES)
                        self.asm.require_version(14)
                    self.asm.extra_masks[group * 31 + index // 8 - 1] |= 1 << (index & 7)
                else:
                    self.asm.retain_masks[group] |= 1 << index
                self.retain_bytes += SLOT_BYTES.get(bank, 0)
            self.retain_bytes += int(bool(self.asm.retain_masks[0]))
            self.retain_bytes += sum(bool(mask) for mask in self.asm.extra_masks[:31])
            layout = ["TZR1", project, frontend.program, frontend.instance, entries]
            canonical = json.dumps(layout, separators=(",", ":")).encode("ascii")
            self.asm.layout_id = hashlib.sha256(canonical).digest()[:16]
        self.mapping = []
        self.array_bounds = {}
        # A single configured preset is static metadata. Repeated calls need
        # the value from the last executed call, including across skipped scans.
        self.live_presets = {}
        seen = set()
        for stmt in frontend.ir:
            if not stmt.preset:
                continue
            pin = stmt.token.text + (".PT" if BLOCK[stmt.op] in ("T", "FW") else ".PV")
            if pin in seen and pin not in self.live_presets:
                kind, _ = frontend.presets.pop(pin)
                slot = frontend.allocate(BANK[kind], stmt.token)
                self.live_presets[pin] = frontend.symbols[pin] = (kind, slot)
            seen.add(pin)
        # Attribute growth in source order, independent of set iteration and
        # allocation order (explicit AT locations are reserved first).
        self.usage = []
        self.record_usage(None)

        def position(addr):
            token = frontend.locations[addr]
            return token.line, token.column, addr

        for addr in sorted(frontend.used, key=position):
            bank = bank_name(addr)
            self.asm.slot(addr, bank)
            if addr in extended:
                self.asm.require_version(9)
            if bank in ("W", "D", "MS", "E", "C"):
                self.asm.require_version(2)
            self.record_usage(frontend.locations[addr])

    def record_usage(self, token):
        # Reserve the trailing END byte even before the last statement.
        self.asm.update_version(1)
        self.usage.append((token, self.asm.version, self.asm.image_size() + 1, self.asm.state_layout()[0]))

    def first_excess(self, label, limit):
        index = {"instruction version": 1, "image bytes": 2, "state bytes": 3}[label]
        return next((row[0] for row in self.usage if row[index] > limit), None)

    def emit(self, *words):
        start = len(self.asm.code)
        self.asm.instruction(*words)
        if self.il_origin is not None:
            self.record_span(start, self.il_origin)
        self.asm.update_version(int(words[0] != "END"))
        required = self.asm.image_size() + int(words[0] != "END")
        if required > MAX_IMAGE:
            raise ValueError(f"image bytes: at least {required} required, format limit {MAX_IMAGE} "
                             f"(code {len(self.asm.code)}, initial {self.asm.initial_size()}, "
                             f"header + CRC {self.asm.header_size() + CRC_BYTES})")

    def operand(self, expr, expected):
        if expected == "LREAL" and untyped_real(expr):
            return "L" + expr.op
        if expr.kind == "INTEGER" and expected in LITERAL_TARGETS:
            if expr.op == "TRUNC" and expected not in INTEGERS:
                raise expr.token.error("TRUNC requires an integer result")
            return expr.op if expr.args else expected + ":" + expr.op
        if expr.kind != expected:
            raise expr.token.error(f"expected {expected}, got {expr.kind}")
        return expr.op

    def materialize(self, expr, kind, temporary):
        operand = self.operand(expr, kind)
        if expr.args or operand in ("TRUE", "FALSE"):
            self.evaluate(expr, kind)
            operand = self.src.allocate(BANK[kind], expr.token, "scratch")
            temporary.append(operand)
            self.emit("ST", operand)
        return operand

    def emit_function(self, expr, kind):
        op, args = expr.op, expr.args
        if op == "TRUNC":
            op = ("TRUNC_LREAL_" if args[0].kind == "LREAL" else "TRUNC_") + kind
        if op in CONVERSIONS:
            self.evaluate(args[0], CONVERSIONS[op][1])
            self.emit(op)
        elif op in SHIFT_OPS:
            if kind not in SHIFT_TYPES:
                raise expr.token.error(f"{op} requires BOOL or a bit string for IN")
            value, count = args
            temporary = []
            operand = self.materialize(count, "INT" if count.kind == "INTEGER" else count.kind, temporary)
            self.evaluate(value, kind)
            self.emit(op, operand)
            self.src.used.difference_update(temporary)
        elif op == "MUX":
            temporary = []
            choices = [arg.op if arg.op in ("TRUE", "FALSE") else self.materialize(arg, kind, temporary)
                       for arg in args[1:]]
            self.evaluate(args[0], "INT" if args[0].kind == "INTEGER" else args[0].kind)
            if expr.token.array_low is not None:
                self.array_bounds[str(len(self.asm.code))] = expr.token.array_low
            self.emit("MUX", *choices)
            self.src.used.difference_update(temporary)
        elif op == "ABS" or op in REAL_MATH:
            self.evaluate(args[0], kind)
            self.emit(op)
        elif op in ("MIN", "MAX"):
            if kind == "BOOL":
                op = "AND" if op == "MIN" else "OR"
            self.evaluate(args[0], kind)
            for arg in args[1:]:
                operand = self.operand(arg, kind)
                if arg.args or operand in ("TRUE", "FALSE"):
                    # MIN/MAX commute. Save only the running result, not all inputs.
                    slot = self.src.allocate(BANK[kind], arg.token, "scratch")
                    self.emit("ST", slot)
                    self.evaluate(arg, kind)
                    self.emit(op, slot)
                    self.src.used.remove(slot)
                else:
                    self.emit(op, operand)
        else:
            # SEL(G, IN0, IN1) and LIMIT(MN, IN, MX) take the middle input
            # in the accumulator. All arguments are evaluated before the call.
            temporary = []
            first = self.materialize(args[0], "BOOL" if op == "SEL" else kind, temporary)
            last = self.materialize(args[2], kind, temporary)
            self.evaluate(args[1], kind)
            if kind == "BOOL" and op == "LIMIT":
                self.emit("AND", last)
                self.emit("OR", first)
            else:
                self.emit(op, first, last)
            self.src.used.difference_update(temporary)

    def evaluate(self, expr, expected):
        previous = self.il_origin
        if previous is not None:
            self.il_origin = expr.token
        self.evaluate_expression(expr, expected)
        self.il_origin = previous

    def evaluate_expression(self, expr, expected):
        op = self.operand(expr, expected)
        if op in ("TRUE", "FALSE"):
            self.emit("LD", "INT:0")
            self.emit("EQ" if op == "TRUE" else "NE", "INT:0")
        elif op in ("RTC", "AS_DINT", "AS_TIME"):
            if expr.args:
                self.evaluate(expr.args[0], "TIME" if op == "AS_DINT" else "DINT")
            self.asm.require_version(18)
            self.asm.code.append({"RTC": 101, "AS_DINT": 102, "AS_TIME": 103}[op])
            self.asm.acc = expected
        elif not expr.args:
            self.emit("LD", op)
        elif op in FUNCTION_INPUTS and op not in ARITHMETIC and op not in COMPARISONS:
            self.emit_function(expr, expected)
        elif op in ("NOT", "NEG_REAL", "NEG_LREAL"):
            self.evaluate(expr.args[0], expected)
            self.emit(op)
        else:
            left, right = expr.args
            kind = expected
            if op in COMPARISONS:
                kind = right.kind if left.kind == "INTEGER" or (right.kind == "LREAL" and untyped_real(left)) else left.kind
                if kind == "INTEGER":
                    kind = "INT"
                if kind == "BOOL":
                    if op not in ("EQ", "NE"):
                        raise expr.token.error("unsupported BOOL comparison")
                    op = "XOR"
            if op == "MOD" and kind not in INTEGERS:
                raise expr.token.error("MOD requires integer operands")
            if kind == "BOOL" and op not in ("AND", "OR", "XOR"):
                raise expr.token.error(f"invalid BOOL operation {op}")
            # Keep the compound operand in the accumulator. Only commute a
            # plain load: no reordering of faults, RTC reads or floating math.
            if (self.optimize and right.args and not left.args and left.op not in ("TRUE","FALSE","RTC")
                    and ((kind in INTEGERS and op in ("ADD","MUL")) or
                         (kind == "BOOL" and op in ("AND","OR","XOR")))):
                left, right = right, left
            # Expressions have no side effects. Spill a compound RHS before loading LHS.
            if right.args or right.op in ("TRUE", "FALSE"):
                self.evaluate(right, kind)
                addr = self.src.allocate(BANK[kind], right.token, "scratch")
                self.emit("ST", addr)
                self.evaluate(left, kind)
                self.src.used.remove(addr)
            else:
                addr = self.operand(right, kind)
                self.evaluate(left, kind)
            self.emit(op, addr)
            if expr.op == "EQ" and kind == "BOOL":
                self.emit("NOT")

    def graph_probes(self):
        # A contact can read a coil before the rung writes it. Resolve the
        # correct scan boundary, omitting signals that need intermediate state.
        writes = {}
        for stmt in self.src.ir:
            if stmt.dest:
                ports = boolean_ports(stmt.op) if stmt.op in BLOCK else ("",)
                for port in ports:
                    writes.setdefault(stmt.token.text + port, []).append(stmt.token.line)
        probes = {}
        for line, name, signal in self.src.probes:
            inverted = re.fullmatch(r"NOT \(([^()]+)\)", signal)
            if inverted:
                signal = inverted[1]
            if signal in ("TRUE", "FALSE"):
                probes[name] = {"constant": (signal == "TRUE") != bool(inverted)}
                continue
            kind, addr = self.src.symbols.get(signal, (None, None))
            changes = self.src.probe_writes.get(name, writes.get(signal, []))
            if kind != "BOOL":
                # Numeric values have no pre-scan copy. Only point to a symbol
                # if the final slot value is still the value at this wire.
                if not inverted and kind in BANK and (not changes or max(changes) <= line):
                    probes[name] = dict(symbol=signal)
                elif not inverted and re.fullmatch(r"[+-]?[0-9]+(?:[.][0-9]+)?", signal):
                    probes[name] = dict(literal=signal)
                continue
            if changes and changes[0] < line < changes[-1]:
                continue
            probes[name] = dict(address=addr, before=bool(changes and line < changes[0]),
                                inverted=bool(inverted))
        return probes

    def emit_block(self, stmt):
        if stmt.op in FIRMWARE:
            expected = FIRMWARE[stmt.op]
            if self.firmware.get(stmt.op) != expected:
                raise stmt.token.error(f"{stmt.op} (0x{expected['id']:04X}) requires firmware ABI v{expected['version']} "
                                       f"(BOOL, TIME) -> BOOL, {expected['state_bytes']} state bytes")
            if "outputs" in expected:
                self.asm.require_version(18)
                definition = self.asm.bind(stmt.op, stmt.token.text)
                pins = [104, definition["index"]]
                temporary = []
                def pin(scalar, addr):
                    area = BANK[scalar]
                    pins.extend((15 if area == "M" else BANKS.index(area), self.asm.slot(addr, area)))
                for kind, expr in zip(expected["inputs"].values(), (stmt.value, *stmt.controls)):
                    # TYPED_CALL samples all pins before writing any result.
                    # Direct VM slots need no accumulator round-trip or scratch RAM.
                    if self.optimize and not expr.args and expr.op in self.src.used and bank_name(expr.op) == BANK[kind]:
                        pin(kind, self.operand(expr, kind))
                        continue
                    self.evaluate(expr, kind)
                    slot = self.src.allocate(BANK[kind], stmt.token, "scratch")
                    self.emit("ST", slot)
                    temporary.append(slot)
                    pin(kind, slot)
                for key in expected["outputs"]:
                    pin(*self.src.symbols[stmt.token.text + "." + key])
                self.asm.code.extend(pins)
                self.asm.acc = None
                self.src.used.difference_update(temporary)
                return
        if stmt.preset:
            pin = stmt.token.text + (".PT" if BLOCK[stmt.op] in ("T", "FW") else ".PV")
            if pin in self.live_presets:
                kind, slot = self.live_presets[pin]
                self.emit("LD", kind + ":" + stmt.preset)
                self.emit("ST", slot)
        # Materialize compound controls before loading the primary BOOL input.
        # They remain live until the call consumes the accumulator and all bits.
        temporary = []
        controls = [self.materialize(expr, "BOOL", temporary) for expr in stmt.controls]
        self.evaluate(stmt.value, "BOOL")
        name = stmt.token.text
        if stmt.op in BISTABLE_INPUTS:
            # Do not update Q1 until both inputs have read the old state.
            if stmt.op == "SR":
                self.emit("NOT")
                self.emit("AND", stmt.dest)
                self.emit("OR", controls[0])
            else:
                self.emit("OR", stmt.dest)
                self.emit("ANDN", controls[0])
            self.emit("ST", stmt.dest)
        elif stmt.op == "CTUD":
            self.emit("CTUD", stmt.dest, self.src.down_edges[stmt.dest], *controls, stmt.preset)
            self.emit("ST", self.src.symbols[name + ".QU"][1])
            self.emit("LD", self.src.symbols[name + ".CV"][1])
            self.emit("EQ", "INT:0")
            self.emit("ST", self.src.symbols[name + ".QD"][1])
        else:
            if BLOCK[stmt.op] == "T":
                self.emit(stmt.op + "_ET", stmt.dest, stmt.preset, self.src.symbols[name + ".ET"][1])
            elif stmt.op in FIRMWARE:
                self.emit(stmt.op, stmt.dest, stmt.preset)
            elif stmt.op in COUNTER_INPUTS:
                self.emit(stmt.op, stmt.dest, *controls, stmt.preset)
            else:
                self.emit(stmt.op, stmt.dest)
            self.emit("ST", self.src.symbols[name + ".Q"][1])
        self.src.used.difference_update(temporary)

    def record_span(self, start, token):
        span = dict(start=start, end=len(self.asm.code), line=token.line, column=token.column, node=token.node)
        if token.frame >= 0:
            span["frame"] = token.frame
        if token.task >= 0:
            span["task"] = token.task
        self.mapping.append(span)

    def build(self):
        open_ifs = []
        for stmt in self.src.ir:
            start = len(self.asm.code)
            t = stmt.token
            self.il_origin = t if t.il else None
            try:
                if stmt.op == "TEXT":
                    self.asm.require_version(18)
                    self.asm.code.extend(stmt.dest)
                    self.asm.acc = None
                elif stmt.op in BLOCK:
                    self.emit_block(stmt)
                elif stmt.op == "ST":
                    self.evaluate(stmt.value, self.src.symbols[t.text][0])
                    self.emit("ST", stmt.dest)
                else:
                    if stmt.value:
                        self.evaluate(stmt.value, "BOOL")
                    self.emit(stmt.op)
            except ValueError as error:
                if str(error).startswith("project.st:"):
                    raise
                raise t.error(str(error)) from None
            if stmt.op == "IF":
                open_ifs.append(t)
            elif stmt.op == "END_IF":
                open_ifs.pop()
            self.record_usage(t)
            if not t.il:
                self.record_span(start, t)
        self.il_origin = None
        if open_ifs:
            raise open_ifs[-1].error("missing END_IF")
        self.emit("END")

    def memory_report(self, image_limit, state_limit, partition_bytes, reserved_bytes):
        asm = self.asm
        image_bytes = asm.image_size()
        usable = min(MAX_IMAGE, image_limit)
        if partition_bytes is not None:
            usable = min(usable, partition_bytes - reserved_bytes)
        image = dict(used_bytes=image_bytes, limit_bytes=usable, free_bytes=usable - image_bytes,
                     partition_bytes=partition_bytes, reserved_bytes=reserved_bytes,
                     target_limit_bytes=image_limit, format_limit_bytes=MAX_IMAGE,
                     header_bytes=asm.header_size(), crc_bytes=CRC_BYTES, initial_bytes=asm.initial_size(),
                     code_bytes=len(asm.code), inline_literal_bytes=asm.literal_bytes)
        size, layout = asm.state_layout()
        budget = min(MAX_STATE, state_limit)
        fixed = sum(layout[key]["bytes"] for key in ("Q", "M", "timer_flags", "history"))
        roles = ("variables", "instances", "graph", "scratch")
        storage = dict.fromkeys(roles, 0)
        bits = dict.fromkeys(roles, 0)
        banks = {}
        for bank in ("M", "E", *SLOT_BYTES):
            if bank != "E" and bank not in layout:
                continue
            slots = {addr: role for addr, role in sorted(self.src.roles.items()) if bank_name(addr) == bank}
            banks[bank] = dict(used=len(slots), capacity=capacity(bank, asm.version), slots=slots)
            for role in slots.values():
                if bank == "M":
                    bits[role] += 1
                elif bank in SLOT_BYTES:
                    storage[role] += SLOT_BYTES[bank]
        fixed += layout.get("extra_m", {}).get("bytes", 0)
        storage["instances"] += asm.firmware_bytes
        if fixed + sum(storage.values()) != size:
            raise ValueError("inconsistent UCODE slot accounting")
        state = dict(used_bytes=size, limit_bytes=budget, free_bytes=budget - size,
                     target_limit_bytes=state_limit, format_limit_bytes=MAX_STATE,
                     fixed_bytes=fixed, allocated_bytes=storage, m_bits=bits,
                     layout=layout, banks=banks)
        # The accumulator VM has no operand stack in the resource. Native stack
        # requirements depend on the linked firmware and cannot be inferred here.
        retain = dict(variables=sorted(self.src.paths.get(key, key) for key in self.src.retained), data_bytes=self.retain_bytes,
                      record_bytes=(36 + len(asm.extra_masks) if asm.extra_masks or any(asm.retain_masks[8:]) else 32) + self.retain_bytes if self.retain_bytes else 0,
                      layout_id=asm.layout_id.hex() if self.retain_bytes else None)
        return dict(image=image, state=state, retain=retain, operand_stack_bytes=0, native_stack_bytes=None)


def graph_locations(source, metadata):
    """Bind graphical endpoint identities to each expanded instance's instruction range."""
    if "TIZI_LD " not in source:
        return
    drawings = {}
    drawing = None
    for raw in source.splitlines():
        line = raw.strip()
        header = re.match(r"^(?:PROGRAM|FUNCTION_BLOCK|FUNCTION)\s+(\w+)", line)
        if header:
            drawing = drawings.setdefault(header[1].upper(), (set(), []))
        elif line in ("END_PROGRAM", "END_FUNCTION", "END_FUNCTION_BLOCK"):
            drawing = None
        elif drawing is not None:
            mark = re.fullmatch(r"\(\* TIZI_LD (\d+) \*\)", line)
            if mark:
                drawing[0].add(int(mark[1]))
            wire = re.fullmatch(r"\(\* TIZI_WIRE (\d+) (\w+|-) (\d+) ([\w:]+|-) \*\)", line)
            if wire:
                drawing[0].update((int(wire[1]), int(wire[3])))
                drawing[1].append((int(wire[1]), wire[2].strip("-"), int(wire[3]), wire[4].strip("-")))

    ranges = {}
    for span in metadata["instructions"]:
        if span["end"] <= span["start"]:
            continue
        key = span.get("frame", 0), span["node"]
        ranges.setdefault(key, [span["start"], span["end"]])[1] = span["end"]

    graph = []
    for index, frame in enumerate(metadata["frames"]):
        nodes, wires = drawings.get(frame["pou"].upper(), ((), ()))
        if not nodes:
            continue
        # Rails, constants and aliases may produce no instructions. Use their
        # first executable consumer, or the producer for a terminal rail.
        locations = {n: ranges[index, n] for n in nodes if (index, n) in ranges}
        upstream = {}
        for src, _, dst, _ in wires:
            upstream.setdefault(dst, []).append(src)
        pending = sorted(locations, key=locations.get)
        for dst in pending:
            for src in upstream.get(dst, ()):
                if src not in locations:
                    locations[src] = locations[dst]
                    pending.append(src)
        for node in sorted(nodes):
            if node in locations:
                start, end = locations[node]
                graph.append(dict(frame=index, node=node, start=start, end=end))
        for src, out_pin, dst, in_pin in wires:
            span = locations.get(dst, locations.get(src))
            if span:
                graph.append(dict(frame=index, src=src, output=out_pin, dst=dst, input=in_pin,
                                  start=span[0], end=span[1]))
    if graph:
        metadata["graph"] = graph


def needs_linking(source):
    """Keep legacy programs' unqualified symbol names, including CTD's LD pin."""
    words = [t.text for t in tokenize(source, [])]
    if words.count("PROGRAM") != 2 or words.count("TASK") != 1 or "WITH" not in words:
        return True
    if any(word.startswith(("'", '"', "D#", "DATE#", "TOD#", "DT#", "TIME_OF_DAY#", "DATE_AND_TIME#")) for word in words):
        return True
    if any(k in words for k in ("STARTUP", "SINGLE", "WATCHDOG", "FOR", "WHILE", "REPEAT", "EXIT", "CASE", "ELSIF", "WSTRING", "RTC", "STRING", "LEN", "CONCAT", "DT_TO_DATE",
                                "DT_TO_TOD", "CONCAT_DATE_TOD", "DATE", "TOD", "DT", "TIME_OF_DAY",
                                "DATE_AND_TIME", "TYPE", "ARRAY", "STRUCT", "FUNCTION", "FUNCTION_BLOCK", "VAR_GLOBAL", "VAR_EXTERNAL",
                                "VAR_INPUT", "VAR_OUTPUT", "VAR_TEMP", "VAR_IN_OUT", "CONSTANT")):
        return True
    start = max((i + 1 for i, word in enumerate(words) if word == "END_VAR"), default=2)
    if "," in words[:start]:
        return True
    return (words[start] in ("INITIAL_STEP", "STEP", "LD", "LDN", "CAL") or
            words[start+1:start+2] == [":"])


def compile_st(source, *, di=4, do=4, image_limit=MAX_IMAGE, state_limit=MAX_STATE, instruction_limit=255,
               partition_bytes=None, reserved_bytes=0, project="", firmware=None, resource_format=1, optimize=False, graph=None):
    if not 1 <= instruction_limit <= 255:
        raise ValueError("instruction limit must be in 1..255")
    if reserved_bytes < 0 or (partition_bytes is None and reserved_bytes) or (
            partition_bytes is not None and reserved_bytes >= partition_bytes):
        raise ValueError("reserved bytes require a larger program partition")
    linked = needs_linking(source)
    front = Frontend("" if linked else source)
    if linked:
        from tizi_link import Linker
        linker = Linker(source)
        linker.link(front)
    front.parse()
    if linked:
        front.values.lower(front)
    if firmware is not None and not isinstance(firmware, dict):
        raise ValueError("expected a firmware block registry")
    direct = graph_ir(front, graph) if not linked else False
    check(front)
    optimization = {}
    if optimize:
        # Verify the unoptimized body too, including constant-false branches.
        from copy import deepcopy
        Backend(deepcopy(front, {id(front.tokens): None}), project, firmware or {}).build()
        optimization = optimize_ir(front)
        check(front)
    backend = Backend(front, project, firmware or {}, optimize)
    backend.build()
    if instruction_limit < 14:
        image_limit = min(LEGACY_IMAGE, image_limit)
        state_limit = min(LEGACY_STATE, state_limit)
    memory = backend.memory_report(image_limit, state_limit, partition_bytes, reserved_bytes)
    rom, ram = memory["image"], memory["state"]
    for label, need, limit in (("DI", backend.asm.count["I"], di), ("DO", backend.asm.count["Q"], do),
                               ("instruction version", backend.asm.version, instruction_limit),
                               ("image bytes", rom["used_bytes"], rom["limit_bytes"]),
                               ("state bytes", ram["used_bytes"], ram["limit_bytes"])):
        if need > limit:
            message = f"{label}: {need} required, target limit {limit}"
            if label in ("DI", "DO"):
                if need:
                    raise front.locations[("I" if label == "DI" else "Q") + str(need-1)].error(message)
                raise ValueError(message)
            if label == "image bytes":
                message += (f" (code {rom['code_bytes']}, initial {rom['initial_bytes']}, "
                            f"header + CRC {rom['header_bytes'] + CRC_BYTES}, reserved {reserved_bytes})")
            elif label == "state bytes":
                parts = ", ".join(f"{k} {v}" for k, v in ram["allocated_bytes"].items())
                message += f" (fixed {ram['fixed_bytes']}, {parts})"
            token = backend.first_excess(label, limit)
            if token:
                raise token.error(message)
            raise ValueError(message)
    image = backend.asm.image(front.period, front.initial)
    metadata = dict(ir=dict(version=1, statements=len(front.ir), direct_graph=direct, optimization=optimization),
                    instruction_version=image[5], program=front.program, instance=front.instance, period_ms=front.period,
                    sha256=hashlib.sha256(image).hexdigest(), image_bytes=len(image), memory=memory,
                    state_bytes=int.from_bytes(image[16:18], "little"), symbols=front.symbols, locations=front.addresses,
                    instructions=backend.mapping, probes=backend.graph_probes(), presets=front.presets)
    if backend.asm.firmware:
        metadata["firmware"] = [dict(entry, instance=front.paths.get(key, key))
                                for key, entry in backend.asm.firmware.items()]
    if backend.array_bounds:
        metadata["array_bounds"] = backend.array_bounds
    if linked:
        linker.metadata(metadata)
    else:
        metadata["frames"] = [dict(path=front.instance, pou=front.program)]
        for span in backend.mapping:
            span["frame"] = 0
    graph_locations(source, metadata)
    tasks = metadata.get("tasks", [])
    if any(t.get("watchdog_ms") for t in tasks):
        if instruction_limit < 18:
            raise ValueError("task watchdog requires a Resource v2 target")
        resource_format = 2
    if resource_format == 2:
        if not linked:
            tasks = [dict(name=front.task, resource=front.resource, start=0, end=len(backend.asm.code)-1,
                          period_ms=front.period)]
            metadata["tasks"] = tasks
        from tizi_image import upgrade, unpack, BUILD
        image = upgrade(image, tasks, source.encode("utf-8"))
        overhead = len(image) - rom["used_bytes"]
        if len(image) > rom["limit_bytes"]:
            raise ValueError(f"image bytes: {len(image)} required including resource v2 sections")
        rom["header_bytes"] += overhead
        rom["used_bytes"] += overhead
        rom["free_bytes"] -= overhead
        metadata.update(build_id=unpack(image)[BUILD].hex(), sha256=hashlib.sha256(image).hexdigest(),
                        image_bytes=len(image))
    elif resource_format != 1:
        raise ValueError("unknown resource format")
    metadata.setdefault("build_id", metadata["sha256"])
    from tizi_image import migration
    metadata["migration"] = migration(metadata, project)
    metadata["format"] = resource_format
    metadata["source_sha256"] = hashlib.sha256(source.encode("utf-8")).hexdigest()
    return image, metadata


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("--optimize", action="store_true")
    cli.add_argument("--graph", type=Path, help="source LD/FBD network")
    cli.add_argument("--resource-format", type=int, choices=(1, 2), default=1)
    cli.add_argument("--firmware", type=json.loads, default={}, help="target firmware_blocks JSON object")
    cli.add_argument("--project", default="", help="stable project name for RETAIN isolation")
    cli.add_argument("-o", "--output", type=Path, required=True)
    for key, limit in (("di", 4), ("do", 4), ("image_limit", MAX_IMAGE), ("state_limit", MAX_STATE),
                       ("instruction_limit", 255), ("partition_bytes", None), ("reserved_bytes", 0)):
        cli.add_argument("--" + key.replace("_", "-"), type=int, default=limit)
    args = cli.parse_args()
    try:
        target = args.output
        if target.suffix != ".tzr" or target.resolve() == args.source.resolve():
            raise ValueError("expected a separate .tzr output file")
        image, metadata = compile_st(args.source.read_text(encoding="utf-8"), di=args.di, do=args.do,
                                     image_limit=args.image_limit, state_limit=args.state_limit,
                                     optimize=args.optimize, graph=args.graph.read_text() if args.graph else None,
                                     instruction_limit=args.instruction_limit, resource_format=args.resource_format, project=args.project, firmware=args.firmware,
                                     partition_bytes=args.partition_bytes, reserved_bytes=args.reserved_bytes)
        with TemporaryDirectory(dir=target.parent) as tmp:
            binary = Path(tmp) / target.name
            binary.write_bytes(image)
            mapping = binary.with_suffix(".map.json")
            mapping.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
            # Keep a content-addressed symbol file alongside the latest-build alias.
            symbols = binary.with_suffix(".tzsym")
            symbols.write_bytes(mapping.read_bytes())
            symbols.replace(target.with_name(metadata["build_id"] + ".tzsym"))
            mapping.replace(target.with_suffix(".map.json"))
            binary.replace(target)
    except (OSError, ValueError, RecursionError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
