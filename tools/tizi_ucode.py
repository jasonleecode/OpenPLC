#!/usr/bin/env python3
"""Compile the single-program ST subset emitted by TiZi to a UCODE resource."""
import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory

from tizi_resource import Assembler

TOKEN = re.compile(r"\s+|\(\*.*?\*\)|//[^\n]*|(?:T|TIME)#[0-9]+(?:MS|S|M|H)\b|"
                   r"%[A-Z]+[0-9]+(?:\.[0-9]+)*|[A-Z_][A-Z_0-9]*|[0-9]+|"
                   r":=|<>|<=|>=|.", re.I | re.S | re.ASCII)
BANK = {"BOOL": "M", "INT": "W", "DINT": "D", "TIME": "MS"}
BLOCK = {"TON": "T", "TOF": "T", "TP": "T", "R_TRIG": "E", "F_TRIG": "E"}
BINARY = {"OR": (1, "OR"), "XOR": (2, "XOR"), "AND": (3, "AND"),
          "=": (4, "EQ"), "<>": (4, "NE"), "<": (5, "LT"), "<=": (5, "LE"),
          ">": (5, "GT"), ">=": (5, "GE"), "+": (6, "ADD"), "-": (6, "SUB"),
          "*": (7, "MUL"), "/": (7, "DIV")}


@dataclass(frozen=True)
class Token:
    text: str
    line: int
    column: int
    node: int

    def error(self, message):
        origin = f" LD #{self.node}" if self.node else ""
        return ValueError(f"project.st:{self.line}:{self.column}{origin}: {message}")


def tokenize(source, probes):
    line, column, node = 1, 1, 0
    for match in TOKEN.finditer(source):
        value = match[0]
        if value.startswith("(*"):
            mark = re.fullmatch(r"\(\* TIZI_LD ([0-9]+) \*\)", value)
            if mark:
                node = int(mark[1])
            probe = re.fullmatch(r"\(\* TIZI_PROBE (TIZI_DEBUG_\w+) (.+) \*\)", value)
            if probe:
                probes.append((line, probe[1], probe[2].upper()))
        elif not value.isspace() and not value.startswith("//"):
            yield Token(value.upper(), line, column, node)
        line += value.count("\n")
        column = len(value) - value.rfind("\n") if "\n" in value else column + len(value)
    yield Token("<EOF>", line, column, 0)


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


def duration(token):
    m = re.fullmatch(r"(?:T|TIME)#([0-9]{1,10})(MS|S|M|H)", token.text)
    if not m:
        raise token.error("expected a literal whole-millisecond duration")
    ms = int(m[1]) * {"MS": 1, "S": 1000, "M": 60000, "H": 3600000}[m[2]]
    if ms > 2147483647:
        raise token.error("duration exceeds TIME range")
    return ms


class Frontend:
    """Typed expressions and scan-ordered instructions, independent of byte encoding."""
    def __init__(self, source):
        self.probes = []
        self.tokens = tokenize(source, self.probes)
        self.current = next(self.tokens)
        self.symbols = {}
        self.initial = 0
        self.used = set()
        self.ir = []

    def take(self, expected=None):
        t = self.current
        if t.text == "<EOF>" or (expected and t.text != expected):
            raise t.error(f"expected {expected or 'token'}, got {t.text}")
        self.current = next(self.tokens)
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

    def allocate(self, bank, token):
        for i in range(8):
            addr = bank + str(i)
            if addr not in self.used:
                self.used.add(addr)
                return addr
        raise token.error(f"{bank} slot capacity exceeded (8)")

    def declarations(self):
        pending = []
        while self.accept("VAR"):
            while not self.accept("END_VAR"):
                name = self.name()
                location = self.take() if self.accept("AT") else None
                self.take(":")
                kind = self.name().text
                init = self.take() if self.accept(":=") else None
                self.take(";")
                if kind not in BANK and kind not in BLOCK:
                    raise name.error(f"unsupported type {kind}")
                addr = ""
                if location:
                    m = re.fullmatch(r"%([IQM])X0\.([0-7])", location.text)
                    if kind != "BOOL" or not m:
                        raise location.error(f"unsupported AT address {location.text} for {kind}")
                    addr = m[1] + m[2]
                    if addr in self.used:
                        raise location.error(f"duplicate address {location.text}")
                    self.used.add(addr)
                pending.append((name, kind, addr, init))
        # Reserve explicit AT locations before assigning any unlocated variable.
        for name, kind, addr, init in pending:
            if name.text in self.symbols:
                raise name.error(f"duplicate variable {name.text}")
            if kind in BLOCK:
                addr = self.allocate(BLOCK[kind], name)
                self.symbols[name.text + ".Q"] = ("BOOL", self.allocate("M", name))
            if not addr:
                addr = self.allocate(BANK[kind], name)
            self.symbols[name.text] = (kind, addr)
            if init:
                if kind == "BOOL" and addr.startswith("M") and init.text in ("TRUE", "FALSE"):
                    if init.text == "TRUE":
                        self.initial |= 1 << int(addr[1])
                elif kind in ("INT", "DINT") and init.text == "0":
                    continue
                elif kind == "TIME" and duration(init) == 0:
                    continue
                else:
                    raise init.error(f"unsupported initializer for {name.text}")

    def variable(self, token, suffix=""):
        name = token.text + suffix
        if name not in self.symbols:
            raise token.error(f"unknown variable or unsupported port {name}")
        return self.symbols[name]

    def expression(self, minimum=1):
        t = self.take()
        if t.text == "(":
            left = self.expression()
            self.take(")")
        elif t.text == "NOT":
            left = Expr(t, "BOOL", "NOT", (self.expression(8),))
        elif t.text in ("TRUE", "FALSE"):
            left = Expr(t, "BOOL", t.text)
        elif "#" in t.text:
            left = Expr(t, "TIME", f"TIME:{duration(t)}")
        elif t.text.isdigit() or t.text == "-":
            number = t.text if t.text.isdigit() else "-" + self.take().text
            if not re.fullmatch("-?[0-9]{1,10}", number):
                raise t.error("expected integer literal")
            left = Expr(t, "INTEGER", number)
        else:
            kind, addr = self.variable(t, "." + self.name().text if self.accept(".") else "")
            if kind not in BANK:
                raise t.error("read a function block output such as .Q")
            left = Expr(t, kind, addr)
        while self.current.text in BINARY:
            precedence, op = BINARY[self.current.text]
            if precedence < minimum:
                break
            operator = self.take()
            right = self.expression(precedence + 1)
            kind = "BOOL" if precedence <= 5 else (right.kind if left.kind == "INTEGER" else left.kind)
            left = Expr(operator, kind, op, (left, right))
        return left

    def statement(self):
        t = self.name()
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
            if BLOCK[kind] == "T":
                if set(args) != {"IN", "PT"} or not args["PT"].op.startswith("TIME:"):
                    raise t.error(f"{kind} requires IN and literal PT")
                preset = args["PT"].op.split(":")[1]
                signal = args["IN"]
            else:
                if set(args) != {"CLK"}:
                    raise t.error(f"{kind} requires CLK")
                signal = args["CLK"]
            self.ir.append(Statement(t, kind, signal, addr, preset))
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
        self.name()
        self.take("ON")
        self.take("PLC")
        self.take("TASK")
        task = self.name()
        for word in ("(", "INTERVAL", ":="):
            self.take(word)
        self.period = duration(self.take())
        if not 1 <= self.period <= 65535:
            raise task.error("scan period must be 1..65535 ms")
        for word in (",", "PRIORITY", ":="):
            self.take(word)
        if not self.take().text.isdigit():
            raise task.error("invalid priority")
        for word in (")", ";", "PROGRAM"):
            self.take(word)
        self.instance = self.name().text
        for word in ("WITH", task.text, ":", self.program, ";", "END_RESOURCE", "END_CONFIGURATION"):
            self.take(word)
        if self.current.text != "<EOF>":
            raise self.current.error("only one configuration is supported")


class Backend:
    def __init__(self, frontend):
        self.src = frontend
        self.asm = Assembler()
        self.mapping = []
        for addr in frontend.used:
            bank = addr[:-1]
            self.asm.slot(addr, bank)
            if bank in ("W", "D", "MS", "E"):
                self.asm.extended = True

    def emit(self, *words):
        self.asm.instruction(*words)
        if len(self.asm.code) + 24 > 4096:
            raise ValueError("UCODE resource exceeds 4096 B")

    def operand(self, expr, expected):
        if expr.kind == "INTEGER" and expected in ("INT", "DINT"):
            return expr.op if expr.args else expected + ":" + expr.op
        if expr.kind != expected:
            raise expr.token.error(f"expected {expected}, got {expr.kind}")
        return expr.op

    def evaluate(self, expr, expected):
        op = self.operand(expr, expected)
        if op in ("TRUE", "FALSE"):
            self.emit("LD", "INT:0")
            self.emit("EQ" if op == "TRUE" else "NE", "INT:0")
        elif not expr.args:
            self.emit("LD", op)
        elif op == "NOT":
            self.evaluate(expr.args[0], "BOOL")
            self.emit("NOT")
        else:
            left, right = expr.args
            kind = expected
            if op in ("EQ", "NE", "LT", "LE", "GT", "GE"):
                kind = left.kind if left.kind != "INTEGER" else right.kind
                if kind == "INTEGER":
                    kind = "INT"
                if kind == "BOOL":
                    if op not in ("EQ", "NE"):
                        raise expr.token.error("unsupported BOOL comparison")
                    op = "XOR"
            if kind == "BOOL" and op not in ("AND", "OR", "XOR"):
                raise expr.token.error(f"invalid BOOL operation {op}")
            # Expressions contain no calls. Spill a compound RHS before loading LHS.
            if right.args or right.op in ("TRUE", "FALSE"):
                self.evaluate(right, kind)
                addr = self.src.allocate(BANK[kind], right.token)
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
                name = stmt.token.text + (".Q" if stmt.op in BLOCK else "")
                writes.setdefault(name, []).append(stmt.token.line)
        probes = {}
        for line, name, signal in self.src.probes:
            inverted = re.fullmatch(r"NOT \(([^()]+)\)", signal)
            if inverted:
                signal = inverted[1]
            if signal in ("TRUE", "FALSE"):
                probes[name] = {"constant": (signal == "TRUE") != bool(inverted)}
                continue
            kind, addr = self.src.symbols.get(signal, (None, None))
            if kind != "BOOL":
                continue
            changes = writes.get(signal, [])
            if changes and changes[0] < line < changes[-1]:
                continue
            probes[name] = dict(address=addr, before=bool(changes and line < changes[0]),
                                inverted=bool(inverted))
        return probes

    def build(self):
        for stmt in self.src.ir:
            start = len(self.asm.code)
            t = stmt.token
            try:
                if stmt.value:
                    kind = self.src.symbols[t.text][0] if stmt.op == "ST" else "BOOL"
                    self.evaluate(stmt.value, kind)
                if stmt.op in BLOCK:
                    self.emit(stmt.op, stmt.dest, *([stmt.preset] if stmt.preset else []))
                    self.emit("ST", self.src.symbols[t.text + ".Q"][1])
                elif stmt.op == "ST":
                    self.emit("ST", stmt.dest)
                else:
                    self.emit(stmt.op)
            except ValueError as error:
                if str(error).startswith("project.st:"):
                    raise
                raise t.error(str(error)) from None
            self.mapping.append(dict(start=start, end=len(self.asm.code), line=t.line,
                                     column=t.column, node=t.node))
        self.emit("END")
        return self.asm.image(self.src.period, self.src.initial)


def compile_st(source, *, di=4, do=4, image_limit=4096, state_limit=134):
    front = Frontend(source)
    front.parse()
    backend = Backend(front)
    image = backend.build()
    for label, need, limit in (("DI", image[12], di), ("DO", image[13], do),
                               ("image bytes", len(image), image_limit),
                               ("state bytes", int.from_bytes(image[16:18], "little"), state_limit)):
        if need > limit:
            raise ValueError(f"{label}: {need} required, target limit {limit}")
    metadata = dict(program=front.program, instance=front.instance, period_ms=front.period,
                    sha256=hashlib.sha256(image).hexdigest(), image_bytes=len(image),
                    state_bytes=int.from_bytes(image[16:18], "little"), symbols=front.symbols,
                    instructions=backend.mapping, probes=backend.graph_probes())
    return image, metadata


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("-o", "--output", type=Path, required=True)
    for key, limit in (("di", 4), ("do", 4), ("image_limit", 4096), ("state_limit", 134)):
        cli.add_argument("--" + key.replace("_", "-"), type=int, default=limit)
    args = cli.parse_args()
    try:
        target = args.output
        if target.suffix != ".tzr" or target.resolve() == args.source.resolve():
            raise ValueError("expected a separate .tzr output file")
        image, metadata = compile_st(args.source.read_text(encoding="utf-8"), di=args.di, do=args.do,
                                     image_limit=args.image_limit, state_limit=args.state_limit)
        with TemporaryDirectory(dir=target.parent) as tmp:
            binary = Path(tmp) / target.name
            binary.write_bytes(image)
            mapping = binary.with_suffix(".map.json")
            mapping.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
            mapping.replace(target.with_suffix(".map.json"))
            binary.replace(target)
    except (OSError, ValueError, RecursionError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
