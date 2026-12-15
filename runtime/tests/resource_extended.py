"""Cross-check the assembler and the C loader, including re-sealed bad inputs."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from tizi_resource import assemble
from tizi_ucode import compile_st


def sample(name):
    return (ROOT / f"runtime/examples/{name}.tzil").read_text()


def run(probe, path):
    def trace(blob, inputs, expected, status=0, start=0):
        path.write_bytes(blob)
        frames = "".join(f"{(start + i * 10) % 2**32} {di}\n" for i, di in enumerate(inputs))
        result = subprocess.run([probe, path], text=True, input=frames, capture_output=True, timeout=3)
        actual = [int(v) for v in result.stdout.split()]
        assert (result.returncode, actual) == (status, expected), (result, expected, blob.hex())

    trace(assemble(sample("latch")), [1, 0, 0, 3], [1, 1, 3, 0])
    trace(assemble(sample("branch")), [1, 1, 1, 1, 0], [1, 1, 2, 2, 1])
    trace(assemble(sample("pulses")), [2, 1, 1, 0, 1, 0, 1, 0, 3, 1, 0],
          [2, 1, 0, 2, 9, 10, 13, 14, 1, 0, 2])
    for start in (0, 2**32 - 25):
        trace(assemble(sample("timers")), [0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 1, 1, 1],
              [0, 6, 6, 3, 3, 2, 2, 0, 6, 6, 2, 2, 3], start=start)
    trace(assemble("LD I0\nTOF T0 0\nST Q0\nLD I0\nTP T1 0\nST Q1\nEND"),
          [0, 1, 1, 0, 0], [0, 3, 1, 1, 0])
    # CTUD saturates at both limits. Edges during reset/load are consumed.
    trace(assemble(sample("blocks")), [0,1,1,0,3,0,1,0,1,0,2,0,2,0,2,12,9,1,6,2],
          [2,0,12,0,0,0,1,1,1,1,0,0,2,2,2,2,1,13,2,2])
    trace(assemble("LD I0\nTON T0 0\nST Q0\nLD I0\nTON_ET T1 0 MS0\nST Q1\nEND"),
          [1,1,0,1], [1,3,0,1])
    nested = """LD I0
IF
    LD I1
    IF
        LD I1
        ST Q0
    ELSE
        LD I0
        ST Q1
    END_IF
ELSE
    LDN I0
    ST Q2
END_IF
END"""
    for inp, expected in enumerate((4, 2, 4, 1)):
        trace(assemble(nested), [inp], [expected])
    trace(assemble("LD I0\nIF\nLD INT:1\nDIV INT:0\nEND_IF\nEND"), [0, 1], [0], 3)

    arithmetic = """LD INT:-7
DIV INT:2
MUL INT:-4
SUB INT:2
ST W7
EQ INT:10
ST Q0
LD DINT:-2147483648
ADD DINT:1
ST D7
GT DINT:-2147483648
ST Q1
LD TIME:250
SUB TIME:750
ST MS7
LT TIME:0
ST Q2
LD W7
LE INT:10
ST Q3
LD D7
NE DINT:0
ST Q4
LD MS7
GE TIME:-500
ST Q5
END"""
    trace(assemble(arithmetic), [0], [63])
    for expr in ("LD INT:32767\nADD INT:1", "LD INT:-32768\nSUB INT:1",
                 "LD DINT:-2147483648\nDIV DINT:-1", "LD DINT:10\nDIV DINT:0",
                 "LD DINT:65536\nMUL DINT:65536", "LD TIME:2147483647\nADD TIME:1"):
        trace(assemble("LD I0\nST Q0\n" + expr + "\nEND"), [1], [], 3)

    # Mixed slot, literal and CV operands. LIMIT follows matiec even for MN > MX.
    functions = assemble("""LD I0
CTU C0 I1 2
LD INT:-32767
ABS
MIN CV0
MAX INT:0
LIMIT INT:0 INT:1
EQ INT:1
ST Q0
LD TIME:50
MIN TIME:30
MAX TIME:-20
SEL I0 TIME:-15
LIMIT TIME:-10 TIME:20
EQ TIME:-10
ST Q1
LD DINT:-2147483647
ABS
EQ DINT:2147483647
ST Q2
LD I0
SEL I1 I2
ST Q3
LD CV0
LIMIT INT:0 INT:-2
EQ INT:-2
ST Q4
END""")
    assert functions[5] == 4
    trace(functions, [0, 1, 0, 2, 6, 3], [4, 31, 21, 4, 12, 6])
    for kind, value in (("INT", -32768), ("DINT", -2147483648)):
        trace(assemble(f"LD {kind}:{value}\nABS\nEND"), [0], [], 3)

    # MUX evaluates its index once. Check both extremes and a full u8 table.
    trace(assemble("LD DINT:254\nMUX " + "FALSE " * 254 + "TRUE\nST Q0\nEND"), [0], [1])
    trace(assemble("LD INT:0\nMUX INT:3\nEQ INT:3\nST Q0\nEND"), [0], [1])
    trace(assemble("LD I0\nCTU C0 I1 1\nLD CV0\nMUX CV0 INT:3\nEQ INT:3\nST Q0\nEND"),
          [0, 1, 0, 2], [0, 1, 1, 0])
    for index in ("INT:-1", "DINT:2", "DINT:2147483647", "DINT:-2147483648"):
        for choices in ("I0 I1", "TIME:0 TIME:1"):
            trace(assemble(f"LD {index}\nMUX {choices}\nEND"), [1], [], 3)
    # Changing PT while a completed timer remains latched must not rewrite ET.
    trace(assemble("LD I0\nTON_ET T0 10 MS0\nLD I0\nTON_ET T0 100 MS0\n"
                   "LD MS0\nEQ TIME:10\nST Q0\nEND"), [1,1,1,0], [0,1,1,0])

    for value, rounded, truncated in ((0.5, 0, 0), (-0.5, 0, 0), (1.5, 2, 1), (-1.5, -2, -1),
                                      (2.5, 2, 2), (-2.5, -2, -2), (-32768.5, -32768, -32768)):
        for kind in ("INT", "DINT"):
            for op, expected in (("REAL_TO_", rounded), ("TRUNC_", truncated)):
                trace(assemble(f"LD REAL:{value}\n{op}{kind}\nEQ {kind}:{expected}\nST Q0\nEND"), [0], [1])
    trace(assemble("LD DINT:16777217\nDINT_TO_REAL\nEQ REAL:16777216\nST Q0\nEND"), [0], [1])
    trace(assemble("LD REAL:-2147483648\nREAL_TO_DINT\nEQ DINT:-2147483648\nST Q0\nEND"), [0], [1])
    trace(assemble("LD INT:-32768\nINT_TO_DINT\nDINT_TO_INT\nEQ INT:-32768\nST Q0\nEND"), [0], [1])
    trace(assemble("LD REAL:-0.0\nEQ REAL:0\nST Q0\nLD REAL:1E-45\nGT REAL:0\nST Q1\nEND"), [0], [3])
    trace(assemble("LD REAL:-1.5\nST F7\nLD F7\nSEL I0 REAL:0.75\nLE REAL:0\nST Q0\nEND"), [1,0], [0,1])
    for op in ("LD REAL:1\nDIV REAL:0", "LD REAL:1\nDIV REAL:-0.0", "LD REAL:3E38\nMUL REAL:2",
               "LD REAL:32767.5\nREAL_TO_INT", "LD REAL:-32769\nTRUNC_INT", "LD DINT:32768\nDINT_TO_INT",
               "LD REAL:2147483648\nREAL_TO_DINT", "LD REAL:-2147483904\nTRUNC_DINT"):
        trace(assemble(op + "\nEND"), [0], [], 3)

    for value, op, expected in (("4", "SQRT", "2"), ("-0.0", "SQRT", "0"), ("0", "COS", "1"),
                                ("-0.0", "SIN", "0"), ("0", "EXP", "1"), ("-104", "EXP", "0"),
                                ("-103", "EXP", "1E-45"), ("-3E38", "EXP", "0")):
        trace(assemble(f"LD REAL:{value}\n{op}\nEQ REAL:{expected}\nST Q0\nEND"), [0], [1])
    # Adjacent binary32 inputs on either side of the overflow boundary.
    trace(assemble("LD REAL:88.72283172607422\nEXP\nGT REAL:3.4E38\nST Q0\nEND"), [0], [1])
    for op in ("LD REAL:88.72283935546875\nEXP", "LD REAL:3E38\nEXP", "LD REAL:-1E-45\nSQRT"):
        trace(assemble(op + "\nEND"), [0], [], 3)
    trace(assemble("LD I0\nIF\nLD REAL:-1\nSQRT\nEND_IF\nLD I0\nST Q0\nEND"), [0,1], [0], 3)

    # All banks at maximum, with the last slot in each bank used.
    maximum = assemble(arithmetic[:-3] + """LD I0
R_TRIG E7
CTU C7 I1 1
TON T7 0
ST Q7
END""")
    assert maximum[16] == 134
    trace(maximum, [1], [191])

    for kind, slot, maximum in (("BYTE", "B7", 255), ("WORD", "UW7", 65535),
                                 ("DWORD", "UD7", 4294967295)):
        high = maximum // 2 + 1
        blob = assemble(f"""LD {kind}:0
NOT
ST {slot}
LD INT:1
MUX {kind}:0 {slot}
MIN {kind}:{high}
MAX {kind}:0
LIMIT {kind}:1 {kind}:{maximum}
XOR {kind}:1
AND {kind}:{maximum}
OR {kind}:2
GT {kind}:{high}
ST Q0
END""")
        trace(blob, [0, 1], [1, 1])
    # Compare every width, including a one-bit BOOL, with unbounded Python
    # integers. Use both full-width multiples and the largest signed count.
    for kind, width in (("BOOL", 1), ("BYTE", 8), ("WORD", 16), ("DWORD", 32)):
        value = 1 | (1 << (width - 1))
        mask = (1 << width) - 1
        for n in sorted({0, 1, width - 1, width, width + 1, 2 * width, 2147483647}):
            r = n % width
            expected = (value << n & mask if n < width else 0, value >> n,
                        ((value << r) | (value >> (width - r))) & mask,
                        ((value >> r) | (value << (width - r))) & mask)
            lines = []
            for i, op in enumerate(("SHL", "SHR", "ROL", "ROR")):
                lines.append("LD I0" if kind == "BOOL" else f"LD {kind}:{value}")
                lines.append(f"{op} DINT:{n}")
                if kind != "BOOL":
                    lines.append(f"EQ {kind}:{expected[i]}")
                lines.append(f"ST Q{i}")
            trace(assemble("\n".join(lines + ["END"])), [1],
                  [sum(v << i for i, v in enumerate(expected)) if kind == "BOOL" else 15])
    trace(assemble("LD I0\nCTU C0 I1 3\nLD BYTE:1\nSHL CV0\nEQ BYTE:2\nST Q0\nEND"),
          [1, 0, 1], [1, 1, 0])
    trace(assemble("LD INT:-1\nST W0\nLD I0\nIF\nLD I0\nSHL W0\nEND_IF\nEND"), [0, 1], [0], 3)

    for kind, minimum in (("INT", -32768), ("DINT", -2147483648)):
        for a, b, result in ((17, 5, 2), (17, -5, 2), (-17, 5, -2), (-17, -5, -2),
                             (minimum, -1, 0), (minimum, 0, 0), (minimum, 3, -2),
                             (-1, minimum, -1), (0, 0, 0)):
            trace(assemble(f"LD {kind}:{a}\nMOD {kind}:{b}\nEQ {kind}:{result}\nST Q0\nEND"), [0], [1])
    trace(assemble("LD I0\nCTU C0 I1 5\nLD INT:7\nMOD CV0\nEQ INT:1\nST Q0\nEND"),
          [0, 1, 0, 1], [0, 0, 0, 1])
    for invalid in ("LD I0\nMOD INT:1", "LD W0\nMOD D0", "LD MS0\nMOD MS0",
                    "LD F0\nMOD F1", "LD B0\nMOD B1", "LD W0\nMOD", "LD W0\nMOD W1 W2"):
        try:
            assemble(invalid + "\nEND")
        except ValueError:
            continue
        raise AssertionError(invalid)

    for invalid in ("LD I0\nSHL INT:-1", "LD D0\nROR INT:1", "LD UD0\nSHR F0",
                    "LD B0\nROL TIME:1", "LD UW0\nSHL B0", "LD UD0\nSHL", "LD F0\nSHR W0",
                    "LD BYTE:256", "LD WORD:-1", "LD DWORD:4294967296", "LD B0\nADD B1",
                    "LD UW0\nOR UD0", "LD UD0\nST W0", "LD W0\nAND W1",
                    "LD W0\nCOS", "LD I0\nSQRT", "LD MS0\nEXP", "LD F0\nSIN F1",
                    "LD REAL:NAN", "LD REAL:1E39", "LD REAL:1E-50", "LD F64", "LD F0\nST D0",
                    "LD D0\nREAL_TO_INT", "LD F0\nADD TIME:0", "LD F0\nMUX F1 F2",
                    "LD F7\nLD D7\nLD MS7\nLD W7\nLD I0\nTON T7 0",
                    "LD I0\nMUX I0 I1", "LD MS0\nMUX W0 W1", "LD W0\nMUX",
                    "LD D0\nMUX INT:1 DINT:2", "LD W0\nMUX TRUE W1", "LD W0\nMUX " + "I0 " * 256,
                    "LD I0\nTON_ET T0 1 MS0\nTON_ET T0 1 MS1",
                    "LD I0\nCTUD C0 E0 I1 I2 I3 1\nCTUD C0 E1 I1 I2 I3 2",
                    "LD TIME:0\nABS", "LD I0\nABS", "LD I0\nSEL I1 W0",
                    "LD INT:0\nLIMIT DINT:1 INT:2", "LD DINT:0\nSEL I1 INT:0",
                    "LD W0\nMIN D0", "LD I0\nMAX I1", "LD W0\nADD D0", "LD D0\nST Q0", "LD INT:32768",
                    "LD TIME:1\nDIV TIME:1", "LD I0\nIF", "LD I0\nELSE",
                    "LD I0\nIF\nELSE\nELSE\nEND_IF", "LD I0\nIF\nEND_IF\nST Q0",
                    "LD I0\nR_TRIG E0\nF_TRIG E0", "LD I0\nTOF T0 2\nTP T0 3",
                    "LD I0\nCTU C0 I1 2\nCTD C0 I1 3", "LD I0\nCTU C0 I1 32768",
                    "LD I0\nTON_ET T0 1 MS0\nLD TIME:0\nST MS0",
                    "LD TIME:0\nST MS0\nLD I0\nTP_ET T0 1 MS0",
                    "LD CV0\nST CV0", "LD CV8", "LD DINT:2\nADD CV0",
                    "LD I0\nCTUD C0 E0 I1 I2 I3 1\nR_TRIG E0",
                    "LD I0\nTON_ET T0 1 MS0\nTP_ET T1 1 MS0",
                    "LD I0\nIF\n" * 9 + "END_IF\n" * 9):
        try:
            assemble(invalid + "\nEND")
        except ValueError:
            continue
        raise AssertionError(invalid)

    # Check each conversion at the source limits and across the target limits.
    ranges = {"SINT": (-128, 127), "USINT": (0, 255), "INT": (-32768, 32767),
              "UINT": (0, 65535), "DINT": (-2147483648, 2147483647), "UDINT": (0, 4294967295)}
    for src, (low, high) in ranges.items():
        for dest, (minimum, maximum) in ranges.items():
            for value in sorted({low, high, 0, minimum - 1, minimum, maximum, maximum + 1}):
                if not low <= value <= high:
                    continue
                expr = f"LD {src}:{value}\n{src}_TO_{dest}\n"
                if minimum <= value <= maximum:
                    trace(assemble(expr + f"EQ {dest}:{value}\nST Q0\nEND"), [0], [1])
                else:
                    trace(assemble(expr + "END"), [0], [], 3)

    # The accumulator is a signed 32-bit word even for unsigned operands.
    # Exercise both signs of the high bit across storage, operations and casts.
    for expr, expected in (
            ("LD SINT:-128\nST SI7\nLD SI7\nSINT_TO_DINT", "DINT:-128"),
            ("LD SINT:-127\nABS", "SINT:127"),
            ("LD SINT:-128\nMOD SINT:-1", "SINT:0"),
            ("LD SINT:-9\nDIV SINT:2", "SINT:-4"),
            ("LD USINT:255\nUSINT_TO_UINT\nMUL UINT:257", "UINT:65535"),
            ("LD UINT:65535\nUINT_TO_UDINT\nMUL UDINT:65537", "UDINT:4294967295"),
            ("LD UDINT:4294967295\nST UDI7\nLD UDI7\nDIV UDINT:2", "UDINT:2147483647"),
            ("LD UDINT:4294967295\nMOD UDINT:65536\nUDINT_TO_UINT", "UINT:65535"),
            ("LD UDINT:4294967295\nMOD UDINT:0", "UDINT:0"),
            ("LD UDINT:4294967295\nLIMIT UDINT:1 UDINT:3000000000", "UDINT:3000000000"),
            ("LD UDINT:8\nMAX UDINT:4294967295\nUDINT_TO_DWORD", "DWORD:4294967295"),
            ("LD DWORD:4294967295\nDWORD_TO_UDINT\nMIN UDINT:2147483648", "UDINT:2147483648"),
            ("LD INT:1\nMUX UDINT:4 UDINT:4294967295", "UDINT:4294967295"),
            ("LD REAL:254.5\nREAL_TO_USINT", "USINT:254"),
            ("LD REAL:-127.5\nREAL_TO_SINT", "SINT:-128"),
            ("LD REAL:255.9\nTRUNC_USINT", "USINT:255"),
            ("LD REAL:4294967040\nREAL_TO_UDINT", "UDINT:4294967040"),
            ("LD UDINT:4294967295\nUDINT_TO_REAL", "REAL:4294967296")):
        blob = assemble(expr + "\nEQ " + expected + "\nST Q0\nEND")
        assert blob[5] == 12
        trace(blob, [0], [1])
    for expr in ("LD SINT:-128\nABS", "LD SINT:127\nADD SINT:1", "LD SINT:-128\nDIV SINT:-1",
                 "LD USINT:0\nSUB USINT:1", "LD UINT:65535\nADD UINT:1",
                 "LD UDINT:4294967295\nADD UDINT:1", "LD UDINT:4294967295\nMUL UDINT:4294967295",
                 "LD UDINT:123\nDIV UDINT:0", "LD DINT:-1\nDINT_TO_UDINT",
                 "LD UDINT:2147483648\nUDINT_TO_DINT", "LD UINT:256\nUINT_TO_USINT",
                 "LD REAL:255.5\nREAL_TO_USINT", "LD REAL:4294967296\nREAL_TO_UDINT"):
        trace(assemble(expr + "\nEND"), [0], [], 3)

    def reject(blob, offset, value):
        body = bytearray(blob[:-4])
        body[offset] = value
        trace(body + struct.pack("<I", zlib.crc32(body)), [], [], 2)

    # At ticks 0 and 6 the high-priority writer runs before the reader.
    schedule = (ROOT / "runtime/tests/scheduled.st").read_text()
    image, info = compile_st(schedule)
    assert image[5] == 13 and info["period_ms"] == 10
    trace(image, [0] * 12, [3,3,3,0,0,0,2,2,2,1,1,1])
    reverse = schedule.replace("PRIORITY := 2", "PRIORITY := 0")
    trace(compile_st(reverse)[0], [0] * 9, [2,2,2,0,0,0,3,3,3])
    # Test load, store, MUX, bit addressing and corruption at extended limits.
    trace(assemble("LD I0\nST M127\nLD INT:1\nMUX FALSE M127\nST Q0\nEND"), [1, 0], [1, 0])
    trace(assemble("LD USINT:255\nST USI63\nLD USI63\nEQ USINT:255\nST Q0\nEND"), [0], [1])
    trace(assemble("LD REAL:1.25\nST F12\nLD F12\nADD F12\nEQ REAL:2.5\nST Q0\nEND"), [0], [1])
    wide = assemble("LD W8\nST W8\nLD M8\nST M8\nEND")
    assert wide[52] == 9 and wide[63] == 9
    start = 64 + 18 + 1
    for offset, value in ((5, 12), (52, 8), (52, 65), (63, 129), (start+1, 107), (start+2, 7),
                          (start+2, 9), (start+5, 255), (start+7, 33), (start+9, 31)):
        reject(wide, offset, value)

    bits = assemble("LD DWORD:4294967295\nAND DWORD:2147483648\nST UD0\nEND")
    assert bits[5] == 8 and bits[20:22] == bytes([0, 1]) and bits[32] == 65
    trace(bits, [0], [0])
    # Extension counts, reserved bits, literal tags, arithmetic, missing slot.
    for offset, value in ((5, 7), (20, 9), (20, 144), (21, 9), (21, 17),
                          (27, 185), (27, 192), (32, 34), (32, 68), (39, 57)):
        reject(bits, offset, value)
    reject(assemble("LD INT:1\nMAX INT:2\nLD B0\nEND"), 27, 65)
    real = assemble("LD REAL:1.0\nST F0\nLD F0\nABS\nEND")
    assert real[5] == 6 and real[14] == 16
    # Reseal prefixes ending inside the initialization table or instruction stream.
    retained = compile_st(Path(__file__).with_name("retain.st").read_text())[0]
    trace(retained, [1, 0, 1], [1, 1, 0])
    # No undeclared slots, absent layout ID, invalid REAL or truncated table.
    for i in range(23, 30):
        reject(retained, i, 0x80)
    reject(retained, 61, 0x7f)
    no_layout = bytearray(retained)
    no_layout[30:46] = bytes(16)
    reject(no_layout, 22, 1)
    shifted = assemble("LD DWORD:1\nROR INT:1\nEND")
    assert shifted[5] == 10 and shifted[52] == 83
    # Version downgrade, mismatched IN width, unknown opcode, undeclared slot,
    # non-integer N, malformed literal tag and negative immediate.
    for offset, value in ((5, 9), (52, 82), (52, 84), (53, 0), (53, 176), (53, 129), (55, 128)):
        reject(shifted, offset, value)
    mod = assemble("LD INT:9\nMOD INT:5\nEND")
    assert mod[5] == 11 and mod[50] == 84
    for offset, value in ((5, 10), (50, 85), (51, 0), (51, 129)):
        reject(mod, offset, value)
    # Equal-sized payloads keep the program structurally valid for each mutation.
    for operand in (136, 144, 160, 184):
        altered = bytearray(assemble("LD DINT:9\nMOD DINT:5\nEND"))
        altered[47] = operand if operand != 136 else 144
        reject(altered, 53, operand)
    integers = assemble("LD SINT:-1\nSINT_TO_INT\nEND")
    assert integers[52:58] == bytes([32, 192, 255, 85, 0x70, 255])
    # Version, extended masks/counts, slot references, opcode and conversion signature.
    for offset, value in ((5, 11), (46, 1), (49, 1), (50, 9), (51, 144), (53, 64),
                          (53, 193), (55, 86), (56, 0x80), (56, 0x72), (56, 0x7F)):
        reject(integers, offset, value)
    reject(assemble("LD USINT:1\nADD USINT:2\nEND"), 55, 65)
    reject(assemble("LD SINT:1\nADD SINT:2\nEND"), 56, 200)
    for blob in (real, bits, retained, shifted, mod, integers):
        for length in range(20, len(blob) - 4):
            body = bytearray(blob[:length])
            struct.pack_into("<I", body, 8, length + 4)
            trace(body + struct.pack("<I", zlib.crc32(body)), [], [], 2)
    mixed = assemble("LD I0\nTON T7 10\nST Q0\nLD REAL:1.0\nST F7\nLD F7\nGE REAL:1\nST Q1\nEND")
    assert mixed[14] == 0x88
    trace(mixed, [1, 1, 0], [2, 3, 2])
    for offset, value in ((5, 5), (14, 144), (25, 161), (29, 127), (29, 255),
                          (31, 33), (33, 40), (34, 52), (34, 61)):
        reject(real, offset, value)
    for code, op in enumerate(("SQRT", "SIN", "COS", "EXP"), 61):
        math = assemble(f"LD REAL:0\n{op}\nEND")
        assert math[5] == 7 and math[26] == code
        reject(math, 5, 6)
        reject(math, 26, 65)
        reject(math, 21, 136)  # DINT literal cannot feed a REAL function.
    reject(assemble("LD REAL:0\nEND"), 5, 5)
    reject(assemble("LD W0\nINT_TO_DINT\nEND"), 5, 5)
    for bits in (0x7fc00000, 0x7f800000, 0xff800000):
        for offset in (20, 26):
            body = bytearray(real[:-4])
            struct.pack_into("<I", body, offset, bits)
            trace(body + struct.pack("<I", zlib.crc32(body)), [], [], 2)

    for offset, value in ((5, 1), (18, 9), (19, 144), (21, 24), (23, 128),
                          (30, 136), (37, 0), (37, 16), (37, 255)):
        reject(assemble(sample("branch")), offset, value)
    for offset, value in ((23, 8), (29, 0), (35, 2), (36, 12), (38, 128)):
        reject(assemble(sample("pulses")), offset, value)
    # Repeated trigger calls update the same bit immediately, even within a scan.
    edges = assemble("LD I0\nR_TRIG E7\nST Q0\nLD I1\nR_TRIG E7\nST Q1\nEND")
    assert edges[5] == 3
    trace(edges, [0,1,1,3,3,2,0,2], [0,1,1,1,0,2,0,2])
    reject(edges, 5, 2)
    reject(edges, 28, 14)  # R_TRIG and F_TRIG cannot alias
    reject(edges, 29, 8)
    reject(assemble("LD I0\nR_TRIG E0\nCTUD C0 E1 I1 I2 I3 2\nEND"), 26, 0)
    for program in ("LD W0\nMIN W0", "LD D0\nMAX D0", "LD W0\nABS", "LD D0\nABS",
                    "LD I0\nSEL I0 I0", "LD W0\nSEL I0 W0", "LD W0\nLIMIT W0 W0"):
        blob = assemble(program + "\nEND")
        reject(blob, 5, 3)
        reject(blob, 5, 13)
    reject(assemble("LD W0\nABS\nEND"), 22, 47)
    reject(assemble("LD D0\nABS\nEND"), 22, 46)
    reject(assemble("LD I0\nSEL I1 I0\nEND"), 23, 2)
    reject(assemble("LD I0\nSEL I1 I0\nEND"), 24, 24)
    reject(assemble("LD W0\nSEL I0 W0\nEND"), 23, 1)
    reject(assemble("LD W0\nSEL I0 W0\nEND"), 24, 128)
    reject(assemble("LD W0\nLIMIT W0 W0\nEND"), 24, 128)
    reject(assemble("LD W0\nLIMIT W0 W0\nLD D0\nEND"), 23, 8)
    reject(assemble("LD W0\nLIMIT W0 W0\nLD D0\nEND"), 24, 8)
    mux = assemble("LD W0\nMUX INT:2 W0\nEND")
    for offset, value in ((5, 4), (23, 0), (23, 255), (27, 128), (27, 8), (27, 16)):
        reject(mux, offset, value)
    bits = assemble("LD W0\nMUX I0 TRUE\nEND")
    for offset, value in ((5, 4), (23, 0), (24, 1), (25, 26), (25, 255)):
        reject(bits, offset, value)
    reject(assemble("LD W0\nMUX MS0\nEND"), 21, 16)
    timers = assemble("LD I0\nTON_ET T0 1 MS1\nTON_ET T0 2 MS1\nEND")
    for offset, value in ((5, 4), (29, 21), (35, 0)):
        reject(timers, offset, value)
    counters = assemble("LD I0\nCTUD C0 E1 I1 I2 I3 1\nCTUD C0 E1 I1 I2 I3 2\nEND")
    for offset, value in ((5, 4), (32, 0), (32, 9)):
        reject(counters, offset, value)
    reject(assemble("LD I0\nCTU C0 I1 1\nCTU C0 I1 2\nEND"), 27, 16)
    blocks = assemble(sample("blocks"))
    assert blocks[5] == 3
    for offset, value in ((5, 2), (23, 1), (24, 8), (25, 24), (26, 24), (27, 24),
                          (29, 128), (33, 25), (33, 152), (48, 1)):
        reject(blocks, offset, value)
    reject(assemble("LD I0\nTON_ET T0 1 MS0\nLD TIME:0\nST MS1\nEND"), 36, 16)
    reject(assemble("LD TIME:0\nST MS1\nLD I0\nTON_ET T0 1 MS0\nEND"), 27, 16)
    reject(assemble("LD CV0\nEND"), 5, 2)
    reject(assemble("LD CV0\nST W0\nEND"), 23, 24)
    reject(assemble("LD I0\nTON_ET T0 1 MS0\nTP_ET T1 1 MS1\nEND"), 35, 0)
    reject(assemble("LD I0\nCTUD C0 E0 I1 I2 I3 2\nR_TRIG E1\nEND"), 31, 0)
    reject(assemble("LD INT:1\nST W0\nEND"), 25, 128)
    reject(assemble("LD I0\nIF\nLD I1\nEND_IF\nEND"), 25, 9)
    reject(assemble("LD I0\nTON T0 0\nEND"), 22, 11)  # extended op in classic profile


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(sys.argv[1], Path(tmp) / "test.tzr")
