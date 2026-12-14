#!/usr/bin/env python3
"""Assemble TiZi resource instructions (experimental, not general IEC IL)."""
import argparse
from pathlib import Path
import re
import struct
import zlib

OPS = {name: i for i, name in enumerate(
    "LD LDN AND ANDN OR ORN XOR ST NOT TON TOF TP R_TRIG F_TRIG CTU CTD IF ELSE END_IF".split(), 1)}
OPS["END"] = 255
NUMERIC = {name: i for i, name in enumerate(
    "LD ST ADD SUB MUL DIV EQ NE LT LE GT GE".split(), 32)}
BANKS = ("W", "D", "MS")
TYPES = ("INT", "DINT", "TIME")


class Assembler:
    def __init__(self):
        self.code = bytearray()
        self.count = dict.fromkeys(("I", "Q", "M", "T", "E", "C", *BANKS), 0)
        self.instances = set()
        self.branches = []
        self.acc = None
        self.extended = False
        self.ended = False

    def slot(self, name, area):
        if not re.fullmatch(area + "[0-7]", name):
            raise ValueError(f"expected {area}0..{area}7, got {name}")
        index = int(name[-1])
        self.count[area] = max(self.count[area], index + 1)
        return index

    def instance(self, name, area):
        index = self.slot(name, area)
        if name in self.instances:
            raise ValueError(f"duplicate instance {name}")
        self.instances.add(name)
        return index

    def bit(self, name, write=False):
        if not re.fullmatch("[IQM][0-7]", name):
            raise ValueError(f"expected bit address, got {name}")
        if write and name[0] == "I":
            raise ValueError("inputs are read-only")
        return 8 * "IQM".index(name[0]) + self.slot(name, name[0])

    def require(self, kind):
        if self.acc != kind:
            raise ValueError(f"expected {kind} accumulator, got {self.acc or 'empty'}")

    def numeric(self, op, value):
        self.extended = True
        literal = re.fullmatch(r"(INT|DINT|TIME):(-?[0-9]{1,10})", value)
        if literal:
            if op == "ST":
                raise ValueError("cannot write a literal")
            bank = TYPES.index(literal[1])
            width = 2 if bank == 0 else 4
            try:
                data = int(literal[2]).to_bytes(width, "little", signed=True)
            except OverflowError:
                raise ValueError(f"literal out of range: {value}") from None
            address = 128 + bank * 8
        else:
            if value[:-1] not in BANKS:
                raise ValueError(f"unknown numeric operand {value}")
            bank = BANKS.index(value[:-1])
            address = bank * 8 + self.slot(value, BANKS[bank])
            data = b""
        if op != "LD":
            self.require(TYPES[bank])
        if bank == 2 and op in ("MUL", "DIV"):
            raise ValueError("TIME supports addition, subtraction and comparisons")
        self.code.extend((NUMERIC[op], address))
        self.code.extend(data)
        self.acc = "BOOL" if NUMERIC[op] >= NUMERIC["EQ"] else TYPES[bank]

    def branch(self, op):
        if op == "IF":
            self.require("BOOL")
            if len(self.branches) >= 8:
                raise ValueError("IF nesting exceeds 8")
        else:
            if not self.branches:
                raise ValueError(f"unmatched {op}")
            previous, patch = self.branches.pop()
            if op == previous:
                raise ValueError("duplicate ELSE")
            # Skip the entire delimiter, including ELSE's two-byte target.
            target = len(self.code) + (2 if op == "ELSE" else 0)
            struct.pack_into("<H", self.code, patch, target)
        if op != "END_IF":
            self.branches.append((op, len(self.code)))
            self.code.extend(bytes(2))
        self.acc = None

    def instruction(self, op, *args):
        if self.ended or (op not in OPS and op not in NUMERIC):
            raise ValueError(f"unexpected {op}")
        if not self.code and op not in ("LD", "LDN"):
            raise ValueError("first instruction must be LD or LDN")
        arity = {"NOT": 0, "END": 0, "IF": 0, "ELSE": 0, "END_IF": 0,
                 "CTU": 3, "CTD": 3, "TON": 2, "TOF": 2, "TP": 2}.get(op, 1)
        if len(args) != arity:
            raise ValueError(f"{op} expects {arity} operands")
        if op in NUMERIC and (op not in OPS or not re.fullmatch("[IQM][0-7]", args[0])):
            self.numeric(op, args[0])
            return

        self.code.append(OPS[op])
        if op == "END":
            if self.branches:
                raise ValueError("missing END_IF")
            self.ended = True
            return
        if OPS[op] > OPS["TON"]:
            self.extended = True
        if op in ("IF", "ELSE", "END_IF"):
            self.branch(op)
            return
        if op in ("LD", "LDN"):
            self.acc = "BOOL"
        self.require("BOOL")
        if op in ("TON", "TOF", "TP"):
            if not re.fullmatch("[0-9]{1,10}", args[1]) or int(args[1]) > 0x7fffffff:
                raise ValueError("expected 0..2147483647 milliseconds")
            self.code.extend(struct.pack("<BI", self.instance(args[0], "T"), int(args[1])))
        elif op in ("R_TRIG", "F_TRIG"):
            self.code.append(self.instance(args[0], "E"))
        elif op in ("CTU", "CTD"):
            if not re.fullmatch("[0-9]{1,5}", args[2]) or int(args[2]) > 32767:
                raise ValueError("counter preset must be 0..32767")
            self.code.extend(struct.pack("<BBH", self.instance(args[0], "C"),
                                         self.bit(args[1]), int(args[2])))
        elif op != "NOT":
            self.code.append(self.bit(args[0], op == "ST"))

    def image(self, period_ms, initial_memory):
        if not self.ended:
            raise ValueError("missing END")
        n = self.count
        state = 4 + 4 * n["T"]
        if self.extended:
            state += 2 + 2 * (n["C"] + n["W"]) + 4 * (n["D"] + n["MS"])
        header = struct.pack("<4sBBHIBBBBHBB", b"TZRS", 1, 2 if self.extended else 1,
                             period_ms, 24 + len(self.code), n["I"], n["Q"], n["T"],
                             initial_memory, state, n["W"] | n["D"] << 4, n["MS"] | n["C"] << 4)
        body = header + self.code
        return body + struct.pack("<I", zlib.crc32(body))


def assemble(source, period_ms=10, initial_memory=0):
    if not 1 <= period_ms <= 65535 or not 0 <= initial_memory <= 255:
        raise ValueError("period must be 1..65535 ms and initial memory 0..255")
    assembler = Assembler()
    for number, line in enumerate(source.splitlines(), 1):
        words = line.partition("#")[0].upper().split()
        if words:
            try:
                assembler.instruction(*words)
                if len(assembler.code) + 24 > 4096:
                    raise ValueError("resource exceeds 4096 bytes")
            except ValueError as exc:
                raise ValueError(f"line {number}: {exc}") from None
    return assembler.image(period_ms, initial_memory)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--period-ms", type=int, default=10)
    parser.add_argument("--initial-memory", type=int, default=0, help="initial M byte")
    args = parser.parse_args()
    try:
        if args.source.resolve() == args.output.resolve():
            parser.error("output must differ from source")
        image = assemble(args.source.read_text(encoding="utf-8"), args.period_ms, args.initial_memory)
        args.output.write_bytes(image)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"{args.output}: {len(image)} B image, {image[16]} B state, {args.period_ms} ms")


if __name__ == "__main__":
    main()
