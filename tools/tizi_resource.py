#!/usr/bin/env python3
"""Assemble TiZi UCODE instructions (.tzil) into a Resource file (.tzr)."""
import argparse
import math
from pathlib import Path
import re
import struct
import zlib

def firmware_catalog():
    """Read the same explicit IDs and signatures compiled into the C VM."""
    path = Path(__file__).resolve().with_name("tizi_firmware.def")
    if not path.exists():
        path = path.parent.parent / "runtime/include/tizi_firmware.def"
    catalog = {}
    ids = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith(("TZ_FIRMWARE_TYPED(", "TZ_FIRMWARE_DEVICE(")):
            number, name, version, ni, no, revision, packed, inputs, outputs, size, _ = (
                part.strip() for part in line.partition("(")[2].removesuffix(")").split(","))
            def pins(value):
                return dict(pin.split(":") for pin in value.strip('"').split())
            ins, outs = pins(inputs), pins(outputs)
            if (name in catalog or int(number) in ids or len(ins) != int(ni) or len(outs) != int(no) or
                    not 1 <= len(ins) <= 15 or not 1 <= len(outs) <= 16-len(ins) or ins.keys() & outs.keys()):
                raise ValueError(f"invalid typed descriptor: {name}")
            ids.add(int(number))
            catalog[name] = dict(id=int(number), version=int(version), inputs=ins, outputs=outs,
                                 revision=int(revision), state_bytes=int(size))
            continue
        if not line.startswith("TZ_FIRMWARE_BLOCK("):
            continue
        number, name, version, signal, preset, output, size, _ = (
            word.strip() for word in line.partition("(")[2].removesuffix(")").split(","))
        if (name in catalog or int(number) in ids or not 0x8000 <= int(number) <= 65535 or
                not 1 <= int(version) <= 255 or not 0 <= int(size) <= 255 or
                (signal, preset, output) != ("BOOL", "TIME", "BOOL")):
            raise ValueError(f"invalid firmware descriptor: {name}")
        ids.add(int(number))
        catalog[name] = dict(id=int(number), version=int(version), inputs=[signal, preset],
                             output=output, state_bytes=int(size))
    return catalog


FIRMWARE = firmware_catalog()
OPS = {name: i for i, name in enumerate(
    "LD LDN AND ANDN OR ORN XOR ST NOT TON TOF TP R_TRIG F_TRIG CTU CTD IF ELSE END_IF TON_ET TOF_ET TP_ET CTUD".split(), 1)}
LOOP_OPS = {"LOOP": 26, "END_LOOP": 27, "BREAK_IF": 28, "CHECK_STEP": 29}
OPS.update(LOOP_OPS)
OPS["END"] = 255
FUNCTIONS = {"MIN": 44, "MAX": 45, "ABS": 46, "SEL": 48, "LIMIT": 49, "MUX": 50}
SEL_BIT, MUX_BIT = 24, 25
NUMERIC = {name: i for i, name in enumerate(
    "LD ST ADD SUB MUL DIV EQ NE LT LE GT GE".split(), 32)}
NUMERIC["MOD"] = 84
LEGACY_BITS = {"BYTE": "B", "WORD": "UW", "DWORD": "UD"}
BIT_BANKS = {**LEGACY_BITS, "LWORD": "LW"}
BIT_OPS = {"AND": 65, "OR": 66, "XOR": 67}
SHIFT_OPS = {"SHL": 68, "SHR": 72, "ROL": 76, "ROR": 80}
SHIFT_TYPES = ("BOOL", *BIT_BANKS)
EXT_INTS = {"SINT": "SI", "USINT": "USI", "UINT": "UI", "UDINT": "UDI"}
INTEGERS = ("INT", "DINT", *EXT_INTS, "LINT", "ULINT")
UNSIGNED = ("USINT", "UINT", "UDINT", "ULINT", *BIT_BANKS)
# Never renumber pre-v15 wire types when extending the storage banks.
LEGACY_TYPES = {"INT": "W", "DINT": "D", "TIME": "MS", "REAL": "F", **LEGACY_BITS, **EXT_INTS}
WIDE_TYPES = {"LINT": "LI", "ULINT": "ULI", "LWORD": "LW", "LREAL": "LF"}
LEGACY_BANKS = tuple(LEGACY_TYPES.values())
BANKS = (*LEGACY_BANKS, *WIDE_TYPES.values())
TYPES = (*LEGACY_TYPES, *WIDE_TYPES)
LEGACY_GROUPS = 1 + len(LEGACY_BANKS)  # M plus all numeric groups
HIGH_MASK_BYTES = 31 * LEGACY_GROUPS
WIDE_MASK_BYTES = HIGH_MASK_BYTES + 32 * len(WIDE_TYPES)
CONVERSIONS = {
    "INT_TO_REAL": (52, "INT", "REAL"), "DINT_TO_REAL": (53, "DINT", "REAL"),
    "REAL_TO_INT": (54, "REAL", "INT"), "REAL_TO_DINT": (55, "REAL", "DINT"),
    "INT_TO_DINT": (56, "INT", "DINT"), "DINT_TO_INT": (57, "DINT", "INT"),
    "TRUNC_INT": (58, "REAL", "INT"), "TRUNC_DINT": (59, "REAL", "DINT"),
}
# v12 uses one byte for the source and destination slot types, excluding CV.
CAST, TRUNC_EXT, ABS_SINT = 85, 86, 87
for src in (*INTEGERS, "REAL", "LREAL", *BIT_BANKS):
    for dest in (*INTEGERS, "REAL", "LREAL", *BIT_BANKS):
        if src in INTEGERS or dest in INTEGERS or {src, dest} == {"REAL", "LREAL"}:
            CONVERSIONS.setdefault(f"{src}_TO_{dest}", (CAST, src, dest))
for dest in EXT_INTS:
    CONVERSIONS["TRUNC_" + dest] = (TRUNC_EXT, "REAL", dest)
for dest in INTEGERS:
    CONVERSIONS["TRUNC_LREAL_" + dest] = (TRUNC_EXT, "LREAL", dest)
    if dest in WIDE_TYPES:
        CONVERSIONS["TRUNC_" + dest] = (TRUNC_EXT, "REAL", dest)
ABS_REAL, NEG_REAL = 51, 60
ABS_LINT, ABS_LREAL, NEG_LREAL, SHIFT_LWORD = 88, 89, 90, 91
LEGACY_IMAGE, LEGACY_STATE = 4096, 134
MAX_IMAGE, MAX_STATE = 65536, 8192
HEADER_BYTES, CRC_BYTES = 20, 4
SLOT_BYTES = {"T": 4, "C": 2, "W": 2, "D": 4, "MS": 4, "F": 4, "B": 1, "UW": 2, "UD": 4,
              "SI": 1, "USI": 1, "UI": 2, "UDI": 4, **dict.fromkeys(WIDE_TYPES.values(), 8)}
REAL_MATH = {"SQRT": 61, "SIN": 62, "COS": 63, "EXP": 64}


def real_bytes(text, kind="REAL"):
    fmt = "<d" if kind == "LREAL" else "<f"
    if not re.fullmatch(r"[+-]?[0-9]+(?:\.[0-9]+)?(?:E[+-]?[0-9]+)?", text):
        raise ValueError(f"invalid {kind} literal: {text}")
    value = float(text)
    if math.isfinite(value):
        try:
            data = struct.pack(fmt, value)
            if struct.unpack(fmt, data)[0] or not re.search("[1-9]", text.split("E")[0]):
                return data
        except OverflowError:
            pass
    raise ValueError(f"{kind} literal out of range: {text}")


def capacity(bank, version=18):
    if bank in WIDE_TYPES.values() and version < 15:
        return 0
    if version < 13:
        return 8
    if version == 13:
        return 128 if bank == "M" else 64 if bank in BANKS else 8
    if version >= 18 and bank in ("C", "E"):
        return 128
    return 232 if bank == "M" else 255 if bank in BANKS else 32 if bank in ("T", "C", "E") else 8


def flag_bytes(count):
    return max(1, (count + 7) // 8)


def bank_name(address):
    return address.rstrip("0123456789")


class Assembler:
    def __init__(self):
        self.code = bytearray()
        self.slot_initial = {}
        self.retain_masks = bytearray(1 + len(BANKS))
        self.extra_masks = bytearray()
        self.layout_id = bytes(16)
        self.literal_bytes = 0
        self.count = dict.fromkeys(("I", "Q", "M", "T", "E", "C", *BANKS), 0)
        self.instances = {}
        self.firmware = {}
        self.firmware_bytes = 0
        self.time_writes = set()
        self.branches = []
        self.loop_exits = []
        self.acc = None
        self.version = 1
        self.ended = False

    def slot(self, name, area):
        if not re.fullmatch(area + r"(?:0|[1-9][0-9]{0,2})", name) or int(name[len(area):]) >= capacity(area):
            raise ValueError(f"expected {area}0..{area}{capacity(area)-1}, got {name}")
        if area in WIDE_TYPES.values():
            self.require_version(15)
        if area in EXT_INTS.values():
            self.require_version(12)
        if area == "F":
            self.require_version(6)
        if area in BIT_BANKS.values():
            self.require_version(8)
        index = int(name[len(area):])
        if index >= capacity(area, 17):
            self.require_version(18)
        elif index >= capacity(area, 13):
            self.require_version(14)
        elif index >= 8:
            self.require_version(13)
        self.count[area] = max(self.count[area], index + 1)
        return index

    def require_version(self, minimum):
        self.version = max(self.version, minimum)

    def instance(self, name, area, binding=None, repeat_version=5):
        index = self.slot(name, area)
        if name in self.instances:
            if binding is None or self.instances[name] != binding:
                raise ValueError(f"conflicting instance {name}")
            self.require_version(repeat_version)
        self.instances[name] = binding
        return index

    def bit(self, name, write=False):
        if not re.fullmatch("[IQM][0-9]+", name):
            raise ValueError(f"expected bit address, got {name}")
        if write and name[0] == "I":
            raise ValueError("inputs are read-only")
        index = self.slot(name, name[0])
        # 24 and 25 are reserved for MUX constants.
        return 24 + index if index >= 8 else 8 * "IQM".index(name[0]) + index

    def require(self, kind):
        if self.acc != kind:
            raise ValueError(f"expected {kind} accumulator, got {self.acc or 'empty'}")

    def numeric_operand(self, op, value):
        self.require_version(2)
        literal = re.fullmatch(r"(INT|DINT|SINT|USINT|UINT|UDINT|LINT|ULINT|TIME|BYTE|WORD|DWORD|LWORD):(-?[0-9]{1,20})", value)
        if value.startswith("CV"):
            if op == "ST":
                raise ValueError("counter CV is read-only")
            self.require_version(3)
            bank = 0
            index = self.slot("C" + value[2:], "C")
            if index >= 8:
                self.code.append(107)
                address = index
            else:
                address = 24 + index
            data = b""
        elif value.startswith(("REAL:", "LREAL:")):
            if op == "ST":
                raise ValueError("cannot write a literal")
            self.require_version(6)
            kind, text = value.split(":")
            bank = TYPES.index(kind)
            address, data = 128 + 8 * (bank + 1), real_bytes(text, kind)
        elif literal:
            if op == "ST":
                raise ValueError("cannot write a literal")
            bank = TYPES.index(literal[1])
            width = SLOT_BYTES[BANKS[bank]]
            try:
                data = int(literal[2]).to_bytes(width, "little", signed=TYPES[bank] not in UNSIGNED)
            except OverflowError:
                raise ValueError(f"literal out of range: {value}") from None
            address = 128 + (bank + (bank >= 3)) * 8
        else:
            if bank_name(value) not in BANKS:
                raise ValueError(f"unknown numeric operand {value}")
            bank = BANKS.index(bank_name(value))
            index = self.slot(value, BANKS[bank])
            if bank >= len(LEGACY_BANKS):
                self.code.append(112 + bank - len(LEGACY_BANKS))
                address = index
            elif index >= 8:
                self.code.append(96 + bank)
                address = index
            else:
                address = (bank + (bank >= 3)) * 8 + index
            data = b""
        if TYPES[bank] in WIDE_TYPES:
            self.require_version(15)
        if TYPES[bank] in EXT_INTS:
            self.require_version(12)
        if TYPES[bank] in BIT_BANKS:
            self.require_version(8)
            if op in ("ADD", "SUB", "MUL", "DIV"):
                raise ValueError(f"{op} does not accept {TYPES[bank]}")
        if op in SHIFT_OPS:
            if TYPES[bank] not in ("INT", "DINT"):
                raise ValueError(f"{op} requires INT or DINT for N")
            if literal and int(literal[2]) < 0:
                raise ValueError(f"{op} shift count N must be non-negative")
        elif op not in ("LD", "MUX"):
            self.require(TYPES[bank])
        if bank == 2 and op == "ST":
            if value in self.instances:
                raise ValueError(f"timer ET slot {value} is read-only")
            self.time_writes.add(value)
        if bank == 2 and op in ("MUL", "DIV"):
            raise ValueError("TIME supports addition, subtraction and comparisons")
        self.code.append(address)
        self.code.extend(data)
        self.literal_bytes += len(data)
        return TYPES[bank]

    def mux(self, args):
        if self.acc not in ("INT", "DINT"):
            raise ValueError("MUX requires INT or DINT index")
        if not 1 <= len(args) <= 255:
            raise ValueError("MUX requires 1..255 inputs")
        self.require_version(5)
        bits = args[0] in ("TRUE", "FALSE") or re.fullmatch("[IQM][0-9]+", args[0])
        self.code.extend((MUX_BIT if bits else FUNCTIONS["MUX"], len(args)))
        if bits:
            for value in args:
                literal = value in ("TRUE", "FALSE")
                self.code.append(24 + (value == "TRUE") if literal else self.bit(value))
                self.literal_bytes += int(literal)
            self.acc = "BOOL"
        else:
            self.acc = self.numeric_operand("MUX", args[0])
            for value in args[1:]:
                if self.numeric_operand("MUX", value) != self.acc:
                    raise ValueError("MUX inputs must have the same type")

    def function(self, op, args):
        self.require_version(4)
        if op == "ABS":
            if self.acc in ("LINT", "LREAL", "ULINT"):
                if self.acc != "ULINT":
                    self.code.append(ABS_LINT if self.acc == "LINT" else ABS_LREAL)
                return
            if self.acc == "REAL":
                self.code.append(ABS_REAL)
                return
            if self.acc == "SINT":
                self.code.append(ABS_SINT)
                return
            if self.acc in EXT_INTS:
                return  # Absolute value of an unsigned integer is the input.
            if self.acc not in INTEGERS:
                raise ValueError("ABS requires an integer or REAL")
            self.code.append(FUNCTIONS[op] + (self.acc == "DINT"))
        elif op == "SEL" and self.acc == "BOOL":
            self.code.extend((SEL_BIT, self.bit(args[0]), self.bit(args[1])))
        else:
            self.code.append(FUNCTIONS[op])
            if op == "SEL":
                self.code.append(self.bit(args[0]))
                args = args[1:]
            for value in args:
                self.numeric_operand(op, value)

    def loop(self, op):
        self.require_version(16)
        if op == "LOOP":
            if len(self.branches) >= 8:
                raise ValueError("control nesting exceeds 8")
            self.branches.append((op, len(self.code)))
            self.loop_exits.append([len(self.code)])
            self.code.extend(bytes(2))
        elif op == "END_LOOP":
            if not self.branches or self.branches[-1][0] != "LOOP":
                raise ValueError("unmatched END_LOOP")
            _, patch = self.branches.pop()
            self.code.extend(struct.pack("<H", patch + 2))
            for offset in self.loop_exits.pop():
                struct.pack_into("<H", self.code, offset, len(self.code))
        else:
            self.require("BOOL")
            if op == "BREAK_IF":
                if not self.loop_exits:
                    raise ValueError("BREAK_IF outside loop")
                self.loop_exits[-1].append(len(self.code))
                self.code.extend(bytes(2))
        self.acc = None

    def branch(self, op):
        if op == "IF":
            self.require("BOOL")
            if len(self.branches) >= 8:
                raise ValueError("IF nesting exceeds 8")
        else:
            if not self.branches or self.branches[-1][0] == "LOOP":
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

    def bind(self, op, instance):
        if instance not in self.firmware:
            spec = FIRMWARE[op]
            if len(self.firmware) >= 32 or self.firmware_bytes + spec["state_bytes"] > 255:
                raise ValueError("firmware instance or private state limit exceeded")
            self.firmware[instance] = dict(spec, name=op, index=len(self.firmware), offset=self.firmware_bytes)
            self.firmware_bytes += spec["state_bytes"]
        slot = self.firmware[instance]
        if slot["name"] != op:
            raise ValueError(f"incompatible firmware instance {instance}")
        return slot

    def instruction(self, op, *args):
        if not self.ended and op in FIRMWARE and "outputs" not in FIRMWARE[op]:
            self.require("BOOL")
            if (len(args) != 2 or not re.fullmatch("[A-Z_][A-Z0-9_]*", args[0]) or
                    not re.fullmatch("[0-9]{1,10}", args[1]) or int(args[1]) > 0x7fffffff):
                raise ValueError(f"{op} expects an instance and PT in 0..2147483647 ms")
            self.require_version(17)
            slot = self.bind(op, args[0])
            self.code.extend(struct.pack("<BBI", 30, slot["index"], int(args[1])))
            self.literal_bytes += 4
            return
        if not self.ended and self.acc == "LREAL" and op in (*REAL_MATH, "NEG_LREAL"):
            if args:
                raise ValueError(f"{op} expects 0 operands")
            self.code.append(NEG_LREAL if op == "NEG_LREAL" else REAL_MATH[op] + 34)
            return
        if not self.ended and (op in CONVERSIONS or op == "NEG_REAL" or op in REAL_MATH):
            if args:
                raise ValueError(f"{op} expects 0 operands")
            if op in REAL_MATH:
                opcode, source, target = REAL_MATH[op], "REAL", "REAL"
                self.require_version(7)
            else:
                opcode, source, target = CONVERSIONS.get(op, (NEG_REAL, "REAL", "REAL"))
            self.require(source)
            if source in WIDE_TYPES or target in WIDE_TYPES:
                self.require_version(15)
            if opcode == CAST and source == target:
                return
            self.require_version(6)
            self.code.append(opcode)
            if opcode in (CAST, TRUNC_EXT):
                self.require_version(12)
                self.code.append(TYPES.index(source) << 4 | TYPES.index(target))
            self.acc = target
            return
        if self.ended or (op not in OPS and op not in NUMERIC and op not in FUNCTIONS and op not in SHIFT_OPS):
            raise ValueError(f"unexpected {op}")
        if not self.code and op not in ("LD", "LDN", "LOOP"):
            raise ValueError("first instruction must be LD or LDN or LOOP")
        if op in LOOP_OPS:
            if args:
                raise ValueError(f"{op} expects 0 operands")
            self.code.append(OPS[op])
            self.loop(op)
            return
        if op == "MUX":
            self.mux(args)
            return
        arity = {"ABS": 0, "SEL": 2, "LIMIT": 2, "NOT": 0, "END": 0, "IF": 0, "ELSE": 0, "END_IF": 0,
                 "CTUD": 6, "TON_ET": 3, "TOF_ET": 3, "TP_ET": 3,
                 "CTU": 3, "CTD": 3, "TON": 2, "TOF": 2, "TP": 2}.get(op, 1)
        if len(args) != arity:
            raise ValueError(f"{op} expects {arity} operands")
        if op in SHIFT_OPS:
            if self.acc not in SHIFT_TYPES:
                raise ValueError(f"{op} requires BOOL or a bit string for IN")
            self.require_version(10)
            self.code.append(SHIFT_LWORD + list(SHIFT_OPS).index(op) if self.acc == "LWORD"
                             else SHIFT_OPS[op] + SHIFT_TYPES.index(self.acc))
            self.numeric_operand(op, args[0])
            return
        if self.acc in BIT_BANKS and (op in BIT_OPS or op == "NOT"):
            if op == "NOT":
                width = SLOT_BYTES[BIT_BANKS[self.acc]]
                op, args = "XOR", (f"{self.acc}:{(1 << (8 * width)) - 1}",)
            self.code.append(BIT_OPS[op])
            self.numeric_operand(op, args[0])
            return
        if op in FUNCTIONS:
            self.function(op, args)
            return
        if op in NUMERIC and (op not in OPS or not re.fullmatch("[IQM][0-9]+", args[0])):
            if op == "MOD":
                if self.acc not in INTEGERS:
                    raise ValueError("MOD requires integer operands")
                self.require_version(11)
            self.code.append(NUMERIC[op])
            kind = self.numeric_operand(op, args[0])
            self.acc = "BOOL" if NUMERIC["EQ"] <= NUMERIC[op] <= NUMERIC["GE"] else kind
            return

        self.code.append(OPS[op])
        if op == "END":
            if self.branches:
                raise ValueError("missing END_LOOP" if self.loop_exits else "missing END_IF")
            self.ended = True
            return
        if OPS[op] > OPS["TON"]:
            self.require_version(2)
        if op in ("IF", "ELSE", "END_IF"):
            self.branch(op)
            return
        if op in ("LD", "LDN"):
            self.acc = "BOOL"
        self.require("BOOL")
        if op in ("TON", "TOF", "TP", "TON_ET", "TOF_ET", "TP_ET"):
            if not re.fullmatch("[0-9]{1,10}", args[1]) or int(args[1]) > 0x7fffffff:
                raise ValueError("expected 0..2147483647 milliseconds")
            binding = (op, args[2]) if op.endswith("_ET") else None
            self.code.extend(struct.pack("<BI", self.instance(args[0], "T", binding), int(args[1])))
            self.literal_bytes += 4  # PT
            if op.endswith("_ET"):
                self.require_version(3)
                if args[2] in self.time_writes:
                    raise ValueError(f"timer ET slot {args[2]} is already written")
                index = self.instance(args[2], "MS", args[0])
                if index >= 8:
                    self.require_version(14)
                self.code.append(index)
        elif op in ("R_TRIG", "F_TRIG"):
            self.code.append(self.instance(args[0], "E", op, repeat_version=3))
        elif op in ("CTU", "CTD", "CTUD"):
            if not re.fullmatch("[0-9]{1,5}", args[-1]) or int(args[-1]) > 32767:
                raise ValueError("counter preset must be 0..32767")
            binding = (op, args[1] if op == "CTUD" else None)
            self.code.append(self.instance(args[0], "C", binding))
            if op == "CTUD":
                self.require_version(3)
                self.code.append(self.instance(args[1], "E", args[0]))
                self.code.extend(self.bit(bit) for bit in args[2:4])
            self.code.extend(struct.pack("<BH", self.bit(args[-2]), int(args[-1])))
            self.literal_bytes += 2  # PV
        elif op != "NOT":
            self.code.append(self.bit(args[0], op == "ST"))

    def state_layout(self):
        # Keep the byte order identical to tz_resource_load. Bits in Q, M,
        # timer flags and history occupy fixed bytes even when unused.
        sizes = {"Q": 1, "M": 1, "timer_flags": 2 * flag_bytes(self.count["T"]), "T": SLOT_BYTES["T"] * self.count["T"],
                 "history": flag_bytes(self.count["E"]) + flag_bytes(self.count["C"]) if self.version >= 2 else 0}
        if self.firmware:
            sizes["firmware"] = self.firmware_bytes
        for bank in ("C", *(BANKS if self.version >= 15 else LEGACY_BANKS if self.version >= 12 else BANKS[:7])):
            sizes[bank] = SLOT_BYTES[bank] * self.count[bank]
        if self.version >= 13:
            sizes["extra_m"] = self.extra_memory()
        offset, sections = 0, {}
        for name, size in sizes.items():
            sections[name] = dict(offset=offset, bytes=size)
            offset += size
        return offset, sections

    def extra_memory(self):
        return max(0, (self.count["M"] - 1) // 8)

    def header_size(self):
        if self.version >= 14:
            dependencies = 1 + 8 * len(self.firmware) if self.version >= 17 else 0
            return (72 if self.version >= 15 else 68) + len(self.extra_masks) + dependencies
        if self.version >= 13:
            return 64
        return HEADER_BYTES + (2 if self.version >= 8 else 0) + (30 if self.version >= 12 else 24 if self.version >= 9 else 0)

    def initial_banks(self):
        return BANKS if self.version >= 15 else LEGACY_BANKS if self.version >= 9 else LEGACY_BANKS[3:]

    def initial_size(self):
        return self.extra_memory() + sum(self.count[bank] * SLOT_BYTES[bank] for bank in self.initial_banks())

    def update_version(self, pending_end=0):
        # v14 also changes the initial table and fixed state for old v1 code.
        if self.version < 14 and (self.image_size() + pending_end > LEGACY_IMAGE or
                                  self.state_layout()[0] > LEGACY_STATE):
            self.require_version(14)

    def image_size(self):
        return self.header_size() + self.initial_size() + len(self.code) + CRC_BYTES

    def image(self, period_ms, initial_memory):
        if not self.ended:
            raise ValueError("missing END")
        self.update_version()
        n = self.count
        state, _ = self.state_layout()
        initial = b"".join(self.slot_initial.get(f"{bank}{i}", bytes(SLOT_BYTES[bank]))
                           for bank in self.initial_banks() for i in range(n[bank]))
        size = self.image_size()
        if size > MAX_IMAGE:
            raise ValueError(f"image bytes: {size} required, target limit {MAX_IMAGE}")
        if state > MAX_STATE:
            raise ValueError(f"state bytes: {state} required, target limit {MAX_STATE}")
        initial += (initial_memory >> 8).to_bytes(self.extra_memory(), "little")
        wide = n
        n = {key: min(count, 8) for key, count in wide.items()}
        header = struct.pack("<4sBBHIBBBBHBB", b"TZRS", 1, self.version,
                             period_ms, size, n["I"], n["Q"], n["T"] | n["F"] << 4,
                             initial_memory & 255, state, n["W"] | n["D"] << 4, n["MS"] | n["C"] << 4)
        if self.version >= 8:
            header += bytes((n["B"] | n["UW"] << 4, n["UD"]))
        if self.version >= 9:
            header += self.retain_masks[:8] + self.layout_id
        if self.version >= 12:
            header += self.retain_masks[8:LEGACY_GROUPS] + bytes((n["SI"] | n["USI"] << 4, n["UI"] | n["UDI"] << 4))
        if self.version >= 13:
            header += bytes(wide[bank] for bank in LEGACY_BANKS) + bytes([wide["M"]])
        if self.version >= 14:
            header += bytes((wide["T"], wide["C"], wide["E"], 2 if len(self.extra_masks) > HIGH_MASK_BYTES else bool(self.extra_masks)))
            header += self.extra_masks
        if self.version >= 15:
            header += bytes(wide[b] for b in WIDE_TYPES.values())
        if self.version >= 17:
            header += bytes([len(self.firmware)])
            for block in self.firmware.values():
                signature = (128 | len(block["inputs"]), len(block["outputs"]), block["revision"]) if "outputs" in block else (1, 2, 1)
                header += struct.pack("<H6B", block["id"], block["version"], *signature,
                                      block["state_bytes"], block["offset"])
        body = header + initial + self.code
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
                if assembler.image_size() > MAX_IMAGE:
                    raise ValueError(f"resource exceeds {MAX_IMAGE} bytes")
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
