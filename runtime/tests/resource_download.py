"""Exercise the assembler, Runtime v2 transport, isolated worker and cold reload."""
from pathlib import Path
import hashlib
import struct
import sys
import tempfile
import time
import zlib

from integration import ROOT, server, tcp

sys.path.insert(0, str(ROOT / "tools"))
from tizi_resource import assemble
from tizi_ucode import compile_st

MODE = 8


def check_program(client):
    assert struct.unpack_from("<I", client.status(), 25)[0] == 10
    digest = hashlib.sha256(assemble((ROOT / "runtime/examples/latch.tzil").read_text())).digest()
    assert client.call(0x20) == bytes([1, 0x33, 0, 0]) + digest
    client.call(0x34, b"x", status=1)
    client.call(0x22, bytes(3), status=1)
    client.call(0x25, b"\0")
    assert client.call(0x12) == bytes([1, 0])
    assert client.call(0x34) == bytes(17) + digest + bytes([1, 0, 0]) + bytes(8)
    for tick, expected in enumerate((1, 1, 3), 1):
        client.call(0x25, b"\1")
        assert client.call(0x12) == bytes([1, expected])
        snap = client.call(0x34)
        assert len(snap) == 60 and snap[:17] == struct.pack("<QQB", tick, tick * 10000000, expected)
        assert snap[17:49] == digest
        assert snap[49:54] == bytes([1, int(tick > 1), int(tick > 1), expected, 1])
    client.call(0x11, b"\2")
    snap = client.call(0x34)
    assert snap[16] == 0 and snap[52] == 3
    client.call(0x11, b"\0")
    assert client.call(0x12) == bytes([1, 0])


def check_retain(binary, store):
    text = Path(__file__).with_name("retain.st").read_text()
    image = compile_st(text)[0]
    record = store / "retain.bin"

    def check(c, count, local, bits, output=0):
        s = c.call(0x34)
        assert s[16] == output and s[52:54] == bytes([output, bits]), s.hex()
        assert struct.unpack_from("<hh", s, 58) == (count, local), s.hex()

    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        c.download(image, MODE)
        check(c, 7, -3, 2)
        c.call(0x25, b"\1")
        check(c, 8, -2, 1, 1)
        saved = record.read_bytes()
        assert len(saved) == 54 and saved[:4] == b"TZR1" and saved[4:28] == image[22:46]
        assert saved[28:-4] == struct.pack("<BhiifBHI", 1, 8, -123454, 30, 1.75, 90, 0x7ace, 0x800000ff)
        c.download(image[:-1] + bytes([image[-1] ^ 1]), MODE, wrong_crc=True)
        assert record.read_bytes() == saved
        c.call(0x43)
        c.close()

    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        check(c, 8, -3, 3)
        assert c.call(0x34)[49:52] == bytes([1, 0, 3])
        changed = text.replace(":= 7;", ":= 41;").replace("motor := sticky;", "motor := sticky; localCount := 1 / 0;")
        c.download(compile_st(changed)[0], MODE)
        check(c, 8, -3, 3)
        c.call(0x25, b"\1", status=9)
        assert record.read_bytes() == saved and c.call(0x12)[1] == 0
        c.download(image, MODE)
        check(c, 8, -3, 3)
        c.call(0x25, b"\0")
        check(c, 7, -3, 2)
        assert not record.exists()
        c.call(0x25, b"\1")
        c.download(compile_st(text.replace("total", "otherTotal"))[0], MODE)
        check(c, 7, -3, 2)
        assert not record.exists()
        c.download(image, MODE)
        check(c, 7, -3, 2)
        c.close()

    record.write_bytes(saved[:-1] + bytes([saved[-1] ^ 1]))
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        check(c, 7, -3, 2)
        c.call(0x25, b"\1")
        assert record.read_bytes() == saved
        # Refuse to publish outputs if the checkpoint cannot be replaced.
        record.rename(store / "previous")
        record.mkdir()
        c.call(0x25, b"\1", status=9)
        assert c.call(0x12)[1] == 0
        record.rmdir()
        (store / "previous").rename(record)
        c.call(0x25, b"\0")
        check(c, 7, -3, 2)
        assert not record.exists()
        c.close()


def run(binary, root):
    source = (ROOT / "runtime/examples/latch.tzil").read_text()
    image = assemble(source)
    branch = assemble((ROOT / "runtime/examples/branch.tzil").read_text())
    assert len(image) == 43
    for invalid in ("LD I0\nST I0\nEND", "LD I0", "END", source + "NOT",
                    "LD I0\nTON T0 1\nTON T0 2\nEND", "LD I0\nTON T8 0\nEND",
                    "LD I0\n" + "NOT\n" * 4070 + "END"):
        try:
            assemble(invalid)
        except ValueError:
            continue
        raise AssertionError(invalid)
    check_retain(binary, root / "retain")
    store = root / "installed"
    with server(binary, store) as (_, port):
        c = tcp(port)
        hello, caps = c.hello(), c.call(0x13)
        assert len(hello) == len(caps) == 16 and hello[0] & MODE and caps[5] & 0x18 == 0x18
        assert struct.unpack_from("<I", hello, 3)[0] == 1048576
        limits = struct.pack("<BBBBII", 1, 1, 1, 13, 4096, 134)
        assert c.call(0x36) == limits and c.status()[0] == 4
        c.call(0x36, b"x", status=1)
        c.call(0x40, struct.pack("<BII", 9, 43, 0), status=2)
        c.call(0x40, struct.pack("<BII", MODE, 4097, 0), status=10)
        for n in (-1, -2147483648):
            shift = assemble(f"LD DINT:{n}\nST D0\nLD DWORD:1\nROR D0\nEND")
            c.download(shift, MODE)
            c.call(0x25, b"\1", status=9)
            assert c.call(0x35) == hashlib.sha256(shift).digest() + struct.pack("<BHiB", 5, 14, n, 32)
            assert c.call(0x12)[1] == 0
            c.call(0x25, b"\0")
            c.call(0x35, status=1)
        # Maximum-size image exercises multiple frames and initial memory.
        full = assemble("LD M0\n" + "NOT\n" * 4067 + "ST Q0\nEND", 25, 0)
        assert len(full) == 4096
        c.download(full, MODE)
        assert struct.unpack_from("<I", c.status(), 25)[0] == 25
        c.call(0x25, b"\1")
        assert c.call(0x12)[1] == 1
        c.download(branch, MODE)
        for expected in (1, 1, 2):
            c.call(0x25, b"\1")
            assert c.call(0x12)[1] == expected
        c.call(0x25, b"\0")
        c.call(0x25, b"\1")
        assert c.call(0x12)[1] == 1
        blocks = assemble((ROOT / "runtime/examples/blocks.tzil").read_text())
        c.download(blocks, MODE)
        for expected, elapsed in ((0, 0), (12, 10), (12, 10)):
            c.call(0x25, b"\1")
            snap = c.call(0x34)
            assert snap[16] == expected and snap[17:49] == hashlib.sha256(blocks).digest()
            # Q/M, timer flags, one start time, two edge masks, then CV0 and MS0.
            assert struct.unpack_from("<HI", snap, 52 + 10) == (1, elapsed)
        c.call(0x25, b"\0")
        assert c.call(0x34)[52:] == bytes(16)
        for index in (-1, 2, 2147483647, -2147483648):
            mux = assemble(f"LD I0\nST Q0\nLD DINT:{index}\nMUX INT:1 INT:2\nEND")
            c.download(mux, MODE)
            c.call(0x25, b"\1", status=9)
            assert c.status()[0] == 3 and c.call(0x12)[1] == 0
            c.call(0x34, status=9)
            assert c.call(0x35) == hashlib.sha256(mux).digest() + struct.pack("<BHiB", 3, 10, index, 2)
            c.call(0x25, b"\0")
            c.call(0x35, status=1)
        # First scan succeeds. Second scan must enter Fault and clear outputs.
        fault = assemble("LD D0\nADD DINT:1\nST D0\nLD DINT:2\nSUB D0\n"
                         "ST D1\nLD I0\nST Q0\nLD DINT:10\nDIV D1\nEND")
        c.download(fault, MODE)
        c.call(0x25, b"\1")
        assert c.call(0x12)[1] == 1
        c.call(0x25, b"\1", status=9)
        c.call(0x34, status=9)
        assert c.call(0x35) == hashlib.sha256(fault).digest() + struct.pack("<BH", 1, len(fault)-27)
        assert c.status()[0] == 3 and c.call(0x12)[1] == 0
        c.call(0x25, b"\0")
        c.call(0x35, status=1)
        c.call(0x25, b"\1")
        assert c.call(0x12)[1] == 1
        overflow = assemble("LD INT:32767\nADD INT:1\nEND")
        c.download(overflow, MODE)
        c.call(0x25, b"\1", status=9)
        assert c.call(0x35) == hashlib.sha256(overflow).digest() + struct.pack("<BH", 2, 4)
        for value, op, code in (("-1", "SQRT", 4), ("89", "EXP", 2)):
            math = assemble(f"LD I0\nST Q0\nLD REAL:{value}\n{op}\nEND")
            c.download(math, MODE)
            c.call(0x25, b"\1", status=9)
            assert c.status()[0] == 3 and c.call(0x12)[1] == 0
            c.call(0x34, status=9)
            assert c.call(0x35) == hashlib.sha256(math).digest() + struct.pack("<BH", code, 10)
            c.call(0x25, b"\0")
            c.call(0x35, status=1)
        for operation, code in (("DIV REAL:-0.0", 1), ("MUL REAL:2", 2), ("REAL_TO_DINT", 2)):
            real = assemble(f"LD REAL:3E38\nST F0\n{operation}\nEND")
            c.download(real, MODE)
            c.call(0x25, b"\1", status=9)
            # Fault PC excludes the four-byte F0 initializer.
            assert c.call(0x35) == hashlib.sha256(real).digest() + struct.pack("<BH", code, 8)
            c.call(0x25, b"\0")
        for expression, pc in (("INT:-32768\nABS", 4), ("DINT:-2147483648\nABS", 6),
                               ("SINT:-128\nABS", 3), ("UDINT:4294967295\nUDINT_TO_DINT", 6)):
            overflow = assemble(f"LD {expression}\nEND")
            c.download(overflow, MODE)
            c.call(0x25, b"\1", status=9)
            assert c.call(0x35) == hashlib.sha256(overflow).digest() + struct.pack("<BH", 2, pc)
            c.call(0x25, b"\0")
            assert c.call(0x12)[1] == 0
        c.download(image, MODE)
        check_program(c)
        for bad in (image[:-1] + bytes([image[-1] ^ 1]), assemble("LD I4\nEND")):
            c.call(0x40, struct.pack("<BII", MODE, len(bad), zlib.crc32(bad)))
            c.call(0x41, bytes(4) + bad)
            c.call(0x42, status=8)
            assert (store / "program.bin").read_bytes() == image
            check_program(c)
        c.close()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        check_program(c)
        c.call(0x11, b"\1")
        assert c.call(0x36) == limits and c.status()[0] == 1
        deadline = time.monotonic() + 2
        while c.call(0x12)[1] != 3:
            assert time.monotonic() < deadline
            time.sleep(.01)
        c.close()
    for mode in ("UCODE", "RESOURCE"):  # Canonical name and legacy CLI alias
        with server(binary, root / mode, image=store / "program.bin", mode=mode) as (_, port):
            c = tcp(port)
            c.hello()
            check_program(c)
            c.close()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(sys.argv[1]), Path(tmp))
