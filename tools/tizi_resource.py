#!/usr/bin/env python3
"""Assemble the experimental TiZi boolean instruction subset, not general IEC IL."""
import argparse
from pathlib import Path
import re
import struct
import zlib

OPS = {"LD": 1, "LDN": 2, "AND": 3, "ANDN": 4, "OR": 5, "ORN": 6,
       "XOR": 7, "ST": 8, "NOT": 9, "TON": 10, "END": 255}


def assemble(source, period_ms=10, initial_memory=0):
    if not 1 <= period_ms <= 65535 or not 0 <= initial_memory <= 255:
        raise ValueError("period must be 1..65535 ms and initial memory 0..255")
    code = bytearray()
    counts = dict.fromkeys("IQMT", 0)
    timers = set()
    ended = False
    for number, line in enumerate(source.splitlines(), 1):
        words = line.partition("#")[0].upper().split()
        if not words:
            continue
        op, *args = words
        if ended or op not in OPS or (not code and op not in ("LD", "LDN")):
            raise ValueError(f"line {number}: unexpected {op}")
        code.append(OPS[op])
        if op in ("END", "NOT"):
            if args:
                raise ValueError(f"line {number}: {op} takes no operand")
            ended = op == "END"
            continue
        if op == "TON":
            if (len(args) != 2 or not re.fullmatch(r"T[0-7]", args[0]) or
                    not re.fullmatch(r"[0-9]{1,10}", args[1]) or int(args[1]) > 0x7fffffff):
                raise ValueError(f"line {number}: expected TON T0..T7 milliseconds (0..2147483647)")
            if args[0] in timers:
                raise ValueError(f"line {number}: duplicate timer {args[0]}")
            timers.add(args[0])
            code.extend(struct.pack("<BI", int(args[0][1]), int(args[1])))
        else:
            if len(args) != 1 or not re.fullmatch(r"[IQM][0-7]", args[0]):
                raise ValueError(f"line {number}: expected I, Q or M followed by 0..7")
            if op == "ST" and args[0][0] == "I":
                raise ValueError(f"line {number}: inputs are read-only")
            code.append("IQM".index(args[0][0]) * 8 + int(args[0][1]))
        area, index = args[0]
        counts[area] = max(counts[area], int(index) + 1)
    if not ended:
        raise ValueError("missing END")
    size = 20 + len(code) + 4
    if size > 4096:
        raise ValueError(f"resource needs {size} bytes, maximum is 4096")
    header = struct.pack("<4sBBHIBBBBHH", b"TZRS", 1, 1, period_ms, size,
                         counts["I"], counts["Q"], counts["T"], initial_memory,
                         4 + 4 * counts["T"], 0)
    body = header + code
    return body + struct.pack("<I", zlib.crc32(body))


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
