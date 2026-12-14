"""Exercise the assembler, Runtime v2 transport, isolated worker and cold reload."""
from pathlib import Path
import struct
import sys
import tempfile
import time
import zlib

from integration import ROOT, server, tcp

sys.path.insert(0, str(ROOT / "tools"))
from tizi_resource import assemble

MODE = 8


def check_program(client):
    assert struct.unpack_from("<I", client.status(), 25)[0] == 10
    client.call(0x20, status=2)  # no symbolic debug table in this profile
    client.call(0x25, b"\0")
    assert client.call(0x12) == bytes([1, 0])
    for expected in (1, 1, 3):
        client.call(0x25, b"\1")
        assert client.call(0x12) == bytes([1, expected])
    client.call(0x11, b"\0")
    assert client.call(0x12) == bytes([1, 0])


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
    store = root / "installed"
    with server(binary, store) as (_, port):
        c = tcp(port)
        assert c.hello()[0] & MODE and c.call(0x13)[5] & MODE
        c.call(0x40, struct.pack("<BII", 9, 43, 0), status=2)
        c.call(0x40, struct.pack("<BII", MODE, 4097, 0), status=10)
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
        # First scan succeeds. Second scan must enter Fault and clear outputs.
        fault = assemble("LD D0\nADD DINT:1\nST D0\nLD DINT:2\nSUB D0\n"
                         "ST D1\nLD I0\nST Q0\nLD DINT:10\nDIV D1\nEND")
        c.download(fault, MODE)
        c.call(0x25, b"\1")
        assert c.call(0x12)[1] == 1
        c.call(0x25, b"\1", status=9)
        assert c.status()[0] == 3 and c.call(0x12)[1] == 0
        c.call(0x25, b"\0")
        c.call(0x25, b"\1")
        assert c.call(0x12)[1] == 1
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
