"""Common typed, source-mapped scan IR. No target encoding in the frontends."""
from dataclasses import dataclass, replace
import re
import xml.etree.ElementTree as ET
from tizi_resource import bank_name, INTEGERS, SLOT_BYTES, UNSIGNED


@dataclass(frozen=True)
class Token:
    text: str
    line: int
    column: int
    node: int
    generated: bool = False
    array_low: int = None
    il: bool = False
    frame: int = -1
    task: int = -1

    def error(self, message):
        origin = f" LD #{self.node}" if self.node >= 0 else ""
        return ValueError(f"project.st:{self.line}:{self.column}{origin}: {message}")


@dataclass(frozen=True)
class Expr:
    token: Token
    kind: str
    op: str
    args: tuple = ()


@dataclass(frozen=True)
class Statement:
    token: Token
    op: str
    value: Expr
    dest: str = ""
    preset: str = ""
    controls: tuple = ()


def check(front):
    """Structural checks shared by text, graphical and linked bodies."""
    stack = []
    for stmt in front.ir:
        if stmt.op == "ST":
            target = front.symbols.get(stmt.token.text)
            if not target or target[1] != stmt.dest or stmt.dest.startswith("I"):
                raise stmt.token.error("invalid assignment target")
            if stmt.value is None:
                raise stmt.token.error("missing assignment value")
        if stmt.op in ("IF", "LOOP"):
            stack.append((stmt.op, stmt.token))
        elif stmt.op == "ELSE":
            if not stack or stack[-1][0] != "IF":
                raise stmt.token.error("unexpected ELSE")
            stack[-1] = "ELSE", stack[-1][1]
        elif stmt.op in ("END_IF", "END_LOOP"):
            if not stack or (stack[-1][0] == "LOOP") != (stmt.op == "END_LOOP"):
                raise stmt.token.error("unexpected " + stmt.op)
            stack.pop()
    if stack:
        raise stack[-1][1].error("missing END_LOOP" if stack[-1][0] == "LOOP" else "missing END_IF")


def graph_ir(front, xml):
    """Directly construct the IR for a pure LD/FBD networks.
    Keep stateful networks on the scheduled path until dependencies are explicit.
    """
    if not xml or not front.ir or any(s.op != "ST" for s in front.ir):
        return False
    try:
        root = ET.fromstring(xml)
        if root.tag not in ("LD", "FBD"):
            return False
        nodes = {int(e.attrib["localId"]): e for e in root}
        if len(nodes) != len(root):
            return False
        outputs = {i for i, e in nodes.items() if e.tag in ("coil", "outVariable")}
        if not outputs or any(nodes[i].get("storage", "none") != "none" for i in outputs):
            return False
        if any(e.get("edge", "none") != "none" or e.get("negated") not in (None,"true","false") or
               e.get("instanceName") for e in nodes.values()):
            return False
        def variable(e):
            return (e.findtext("variable") or e.findtext("expression") or "").strip().upper()
        visited, lowered, cached = set(), [], {}
        def read(id):
            if id in cached:
                return cached[id]
            if id in visited:
                raise ValueError
            visited.add(id)
            e = nodes[id]
            at = replace(store.token, node=id)
            def incoming(pin):
                if pin is None or (pin is not e and pin.get("negated") in ("true","1")):
                    raise ValueError
                items = [read(int(c.attrib["refLocalId"])) for c in pin.findall("connectionPointIn/connection")]
                if not items:
                    raise ValueError
                value = items[0]
                for other in items[1:]:
                    value = Expr(at, "BOOL", "OR", (value, other))
                return value
            if e.tag == "leftPowerRail":
                return Expr(at, "BOOL", "TRUE")
            if e.tag in ("inVariable", "contact"):
                key = variable(e)
                kind, addr = front.symbols[key]
                value = Expr(replace(at, text=key), kind, addr)
                if e.get("negated") == "true":
                    value = Expr(at, kind, "NOT", (value,))
                if e.tag == "contact":
                    signal = incoming(e)
                    if signal.op != "TRUE":
                        value = Expr(at, "BOOL", "AND", (signal, value))
                return value
            if e.tag == "block":
                name = e.attrib["typeName"].upper()
                if name not in ("ADD","SUB","MUL","DIV","AND","OR","XOR","EQ","GT","LT","GE","LE","NE"):
                    raise ValueError
                pins = {pin.get("formalParameter","").upper():pin for pin in e.findall("inputVariables/variable")}
                if set(pins) != {"IN1","IN2"}:
                    raise ValueError
                a, b = incoming(pins["IN1"]), incoming(pins["IN2"])
                kind = "BOOL" if name in ("EQ","GT","LT","GE","LE","NE") else a.kind
                return Expr(at, kind, name, (a,b))
            if e is not target:
                raise ValueError
            value = incoming(e)
            return Expr(at, value.kind, "NOT", (value,)) if e.get("negated") == "true" else value
        def shape(expr):
            return expr.kind, expr.op, tuple(map(shape, expr.args))
        # Refuse any discrepancy with the independently scheduled expression.
        for store in front.ir:
            visited.clear()
            node = store.token.node
            if node not in nodes:
                return False
            target = nodes[node] if node in outputs else None
            if target is not None:
                if variable(target) != store.token.text:
                    return False
                outputs.remove(node)
            elif front.roles.get(store.dest) != "graph":
                return False
            expression = read(node)
            if shape(expression) != shape(store.value):
                return False
            lowered.append(replace(store, value=expression))
            cached[node] = Expr(store.token, front.symbols[store.token.text][0], store.dest)
        if outputs:
            return False
        front.ir = lowered
        return True
    except (KeyError, ValueError, ET.ParseError, RecursionError):
        return False


def optimize(front):
    """Fold only exact, in-range operations. Never suppress a possible VM fault."""
    counts = {"folded": 0, "removed": 0, "reused": 0}
    def fold(expr):
        if not expr or not expr.args:
            return expr
        args = tuple(map(fold, expr.args))
        expr = replace(expr, args=args)
        if any(a.args for a in args):
            return expr
        op = expr.op
        if all(a.op in ("TRUE","FALSE") for a in args):
            values = [a.op == "TRUE" for a in args]
            if op == "NOT":
                answer = not values[0]
            elif op in ("AND", "OR", "XOR", "EQ", "NE") and len(values) == 2:
                a, b = values
                answer = {"AND":a and b, "OR":a or b, "XOR":a != b, "EQ":a == b, "NE":a != b}[op]
            else:
                return expr
            literal = "TRUE" if answer else "FALSE"
        elif op in ("ADD","SUB","MUL") and len(args) == 2 and all(
                a.kind in (*INTEGERS,"INTEGER") and re.fullmatch(r"(?:\w+:)?-?\d+", a.op) for a in args):
            a, b = (int(x.op.split(":")[-1]) for x in args)
            answer = {"ADD":a+b, "SUB":a-b, "MUL":a*b}[op]
            if expr.kind == "INTEGER":
                # The result type is contextual. A signed 8-bit bound also
                # avoids erasing intermediate overflows on small targets.
                if not 0 <= answer <= 127:
                    return expr
                literal = str(answer)
            elif expr.kind in INTEGERS:
                from tizi_ucode import BANK
                bits = 8*SLOT_BYTES[BANK[expr.kind]]
                unsigned = expr.kind in UNSIGNED
                if not (0 if unsigned else -(1 << (bits-1))) <= answer < 1 << (bits if unsigned else bits-1):
                    return expr
                literal = f"{expr.kind}:{answer}"
            else:
                return expr
        else:
            return expr
        counts["folded"] += 1
        return replace(expr, op=literal, args=())

    result, stack = [], []
    live = True
    for stmt in front.ir:
        item = replace(stmt, value=fold(stmt.value), controls=tuple(map(fold,stmt.controls)))
        keep = live
        if stmt.op == "IF":
            test = item.value.op
            constant = test in ("TRUE","FALSE")
            stack.append((live, test))
            keep = live and not constant
            live = live and test != "FALSE"
        elif stmt.op == "ELSE":
            parent, test = stack[-1]
            keep = parent and test not in ("TRUE","FALSE")
            live = parent and test != "TRUE"
        elif stmt.op == "END_IF":
            live, test = stack.pop()
            keep = live and test not in ("TRUE","FALSE")
        if keep:
            result.append(item)
    if result:
        counts["removed"] = len(front.ir)-len(result)
        front.ir = result
    # Linear-scan allocation for generated, single-write intermediates only.
    # Do not share a slot across a branch, loop, call, observation or retained state.
    if front.probes or front.initial or any(s.op != "ST" for s in front.ir):
        return counts
    lifetime, forbidden = {}, set(front.slot_initial)
    def visit(expr, index):
        if expr.args:
            for arg in expr.args:
                visit(arg,index)
        elif expr.op in lifetime:
            lifetime[expr.op][1] = index
        else:
            forbidden.add(expr.op)
    for i, stmt in enumerate(front.ir):
        visit(stmt.value, i)
        if stmt.dest in lifetime or stmt.token.text in front.retained:
            forbidden.add(stmt.dest)
        if front.roles.get(stmt.dest) == "graph" and stmt.token.text.startswith(("TIZI_VALUE", "TIZI_SIGNAL", "TIZI_FB")):
            lifetime[stmt.dest] = [i,i]
    rename, ends = {}, {}
    for slot, (start,end) in lifetime.items():
        if slot in forbidden or start == end:
            continue
        available = next((k for k,v in ends.items() if v < start and bank_name(k)==bank_name(slot)),slot)
        ends[available] = end
        if available != slot:
            rename[slot] = available
            front.used.remove(slot)
            front.roles.pop(slot)
    reused = len(rename)
    # Pack unlocated ordinary variables into the gaps. Never relocate an AT
    # binding, initializer, RETAIN field or VM-owned port.
    fixed = {front.symbols[name][1] for name in set(front.addresses) | front.retained}
    fixed.update(front.slot_initial)
    for hole in sorted(tuple(rename), key=lambda a: int(a[len(bank_name(a)):])):
        bank = bank_name(hole)
        candidates = [addr for addr in front.used if bank_name(addr) == bank]
        last = max(candidates, key=lambda a: int(a[len(bank):]))
        if int(last[len(bank):]) <= int(hole[len(bank):]):
            continue
        if last in fixed or front.roles[last] != "variables":
            # An address-stable top slot pins this gap in the physical bank.
            front.roles[hole] = "scratch"
            continue
        rename[last] = hole
        front.used.remove(last)
        front.used.add(hole)
        front.locations[hole] = front.locations.pop(last)
        front.roles[hole] = front.roles.pop(last)
    def rewrite(expr):
        return replace(expr, op=rename.get(expr.op,expr.op), args=tuple(map(rewrite, expr.args)))
    if rename:
        front.ir = [replace(s, dest=rename.get(s.dest,s.dest), value=rewrite(s.value)) for s in front.ir]
        front.symbols = {k:(kind,rename.get(v,v)) for k,(kind,v) in front.symbols.items()}
        counts["reused"] = reused
    return counts
