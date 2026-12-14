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

    # All banks at maximum, with the last slot in each bank used.
    maximum = assemble(arithmetic[:-3] + """LD I0
R_TRIG E7
CTU C7 I1 1
TON T7 0
ST Q7
END""")
    assert maximum[16] == 134
    trace(maximum, [1], [191])

    for invalid in ("LD W0\nADD D0", "LD D0\nST Q0", "LD INT:32768",
                    "LD TIME:1\nDIV TIME:1", "LD I0\nIF", "LD I0\nELSE",
                    "LD I0\nIF\nELSE\nELSE\nEND_IF", "LD I0\nIF\nEND_IF\nST Q0",
                    "LD I0\nR_TRIG E0\nF_TRIG E0", "LD I0\nTOF T0 2\nTP T0 3",
                    "LD I0\nCTU C0 I1 2\nCTD C0 I1 3", "LD I0\nCTU C0 I1 32768",
                    "LD I0\nIF\n" * 9 + "END_IF\n" * 9):
        try:
            assemble(invalid + "\nEND")
        except ValueError:
            continue
        raise AssertionError(invalid)

    def reject(blob, offset, value):
        body = bytearray(blob[:-4])
        body[offset] = value
        trace(body + struct.pack("<I", zlib.crc32(body)), [], [], 2)

    for offset, value in ((5, 1), (18, 9), (19, 144), (21, 24), (23, 128),
                          (30, 136), (37, 0), (37, 16), (37, 255)):
        reject(assemble(sample("branch")), offset, value)
    for offset, value in ((23, 8), (29, 0), (35, 2), (36, 12), (38, 128)):
        reject(assemble(sample("pulses")), offset, value)
    reject(assemble("LD INT:1\nST W0\nEND"), 25, 128)
    reject(assemble("LD I0\nIF\nLD I1\nEND_IF\nEND"), 25, 9)
    reject(assemble("LD I0\nTON T0 0\nEND"), 22, 11)  # extended op in classic profile


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(sys.argv[1], Path(tmp) / "test.tzr")
