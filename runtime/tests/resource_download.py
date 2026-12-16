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
    assert client.call(0x20) == bytes([1, 0xff, 0, 0]) + digest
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
    timing = struct.unpack("<7Q", client.call(0x3c, b"\0"))
    assert timing[0] == 3 and timing[2] <= timing[4] <= timing[3] and timing[5] == timing[3] - timing[2]
    client.call(0x3c, b"\1", status=1)
    client.call(0x11, b"\2")
    snap = client.call(0x34)
    assert snap[16] == 0 and snap[52] == 3
    client.call(0x25, b"\3")
    assert client.call(0x34)[52:54] == bytes([0,1])
    client.call(0x11, b"\0")
    assert client.call(0x12) == bytes([1, 0])


def check_edits(binary, store):
    image = compile_st(Path(__file__).with_name("retain.st").read_text())[0]
    digest = hashlib.sha256(image).digest()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        c.download(image, MODE)

        def edit(action, bank, index, value=b"", status=0):
            return c.call(0x38, digest + bytes([action, bank, index]) + value, status=status)

        def total():
            return struct.unpack_from("<h", c.call(0x34), 58)[0]

        c.call(0x38, bytes(32) + bytes([2, 0, 0, 1, 0]), status=1)
        for op, bank, index, value in [(1, 0, 0, b"x"), (1, 0, 254, bytes(2)), (2, 18, 0, b""),
                                        (3, 0, 0, b"x"), (2, 15, 0, b"\2"), (1, 16, 0, b"\1"),
                                        (2, 3, 0, struct.pack("<f", float("nan")))]:
            edit(op, bank, index, value, status=1)
        assert total() == 7

        def debug(*request, status=0):
            return c.call(0x39, digest + bytes(request), status=status)

        c.call(0x39, bytes(33), status=1)
        for invalid in [(0, 1), (2, 1, 0), (2, 0, 0, 0, 0), (2, 255, 255), (3, 0),
                        (1, 6, 0, 0, 1, 0), (1, 0, 17, 0, 2), (1, 0, 0, 0, 1)]:
            debug(*invalid, status=1)
        debug(2, 0, 0)
        c.call(0x11, b"\1")
        deadline = time.monotonic() + 2
        while c.status()[0] == 1:
            assert time.monotonic() < deadline
        assert c.status()[0] == 2 and debug(0) == digest + bytes([1, 0, 0, 0, 0])
        debug(3)
        assert debug(0)[32] == 2 and c.call(0x34)[:17] == bytes(17)
        edit(1, 0, 0, bytes(2), status=1)
        assert not (store / "retain.bin").exists()
        debug(2)
        debug(1, 3, 0, 0, 8, 0)
        c.call(0x25, b"\1")
        assert debug(0)[32] == 3 and total() == 8
        snap = c.call(0x34)
        assert snap[:17] == struct.pack("<QQB", 1, 10000000, 0) and snap[52] == 1
        assert struct.unpack_from("<h", (store / "retain.bin").read_bytes(), 29)[0] == 8
        c.call(0x25, b"\0")
        assert debug(0) == digest + bytes(3) and total() == 7
        assert edit(1, 0, 0, struct.pack("<h", -9)) == b"" and total() == -9
        assert edit(2, 0, 0, struct.pack("<h", 20)) == bytes([0, 0])
        edit(1, 0, 0, bytes(2), status=1)
        c.call(0x25, b"\1")
        assert total() == 20
        # The forced read is 20. The program stores 21 underneath the overlay.
        assert struct.unpack_from("<h", (store / "retain.bin").read_bytes(), 29)[0] == 21
        assert edit(3, 0, 0) == b"" and total() == 21
        edit(2, 16, 0, b"\0")
        edit(2, 17, 0, b"\0")
        c.call(0x25, b"\1")
        assert total() == 21 and c.call(0x12)[1] == 0
        assert c.call(0x34)[49] == 0
        edit(2, 0, 0, struct.pack("<h", 222))
        assert total() == 222
        debug(2, 0, 0)
        debug(1, 0, 0, 0, 22, 0)
        debug(3)
        assert debug(0)[32] == 2
        c.fd.close()  # No CLOSE command. The transport must release all overrides.
        c = tcp(port)
        c.hello()
        assert total() == 21 and debug(0) == digest + bytes(3)
        c.call(0x25, b"\1")
        assert total() == 22 and debug(0)[32] == 0
        edit(2, 0, 0, struct.pack("<h", 222))
        c.call(0x11, b"\2")
        assert total() == 222
        c.call(0x11, b"\0")
        assert total() == 22
        edit(2, 0, 0, struct.pack("<h", 222))
        c.call(0x25, b"\0")
        assert total() == 7
        wide, info = compile_st(Path(__file__).with_name("wide.st").read_text())
        digest = hashlib.sha256(wide).digest()
        c.download(wide, MODE)
        edit(2, 14, 0, struct.pack("<d", float("inf")), status=1)
        edit(2, 11, 0, struct.pack("<q", -2**44))
        edit(2, 14, 0, struct.pack("<d", 42.25))
        debug(1, 4, 11, 0, *struct.pack("<q", -1))
        c.call(0x25, b"\1")
        assert debug(0)[32] == 3
        layout = info["memory"]["state"]["layout"]
        snap = c.call(0x34)
        assert struct.unpack_from("<q", snap, 52+layout["LI"]["offset"])[0] == -2**44
        assert struct.unpack_from("<d", snap, 52+layout["LF"]["offset"])[0] == 42.25
        edit(3, 11, 0)
        edit(3, 14, 0)
        snap = c.call(0x34)
        assert struct.unpack_from("<q", snap, 52+layout["LI"]["offset"])[0] == -2**44-1
        assert struct.unpack_from("<d", snap, 52+layout["LF"]["offset"])[0] == 43.25
        debug(1, 4, 14, 0, *struct.pack("<d", -1.0))
        edit(2, 14, 0, struct.pack("<d", -2.5))
        debug(3)
        assert debug(0)[32] == 2
        c.call(0x25, b"\1")
        assert debug(0)[32] == 3
        assert struct.unpack_from("<q", c.call(0x34), 52+layout["LI"]["offset"])[0] == -2**44-2
        # The same PC is reachable again after the loop back edge. No iteration
        # may publish a partial state or consume a second scan tick.
        source = Path(__file__).with_name("retain.st").read_text().replace(
            "total := total + 1;", "WHILE total < 10 DO\n total := total + 1;\nEND_WHILE;")
        loop, info = compile_st(source)
        digest = hashlib.sha256(loop).digest()
        c.download(loop, MODE)
        line = next(i for i, s in enumerate(source.splitlines(), 1) if "total := total + 1;" in s)
        pc = next(row["start"] for row in info["instructions"] if row["line"] == line)
        debug(2, *struct.pack("<H", pc))
        for current in (7, 8, 9):
            c.call(0x25, b"\1")
            assert debug(0)[32:35] == struct.pack("<BH", 1, pc)
            c.call(0x3a, bytes(32) + struct.pack("<H", pc), status=1)
            c.call(0x3a, digest + struct.pack("<H", pc + 1), status=1)
            c.call(0x3a, digest + struct.pack("<H", pc))
            frame = c.call(0x33, bytes(4))
            assert frame[:17] == bytes(17) and frame[17:49] == digest
            assert struct.unpack_from("<h", frame, 58)[0] == current
            assert c.call(0x34)[:17] == bytes(17) and total() == 7
        c.call(0x25, b"\1")
        assert total() == 10 and debug(0)[32] == 0
        c.call(0x3a, digest + struct.pack("<H", pc), status=1)
        c.call(0x25, b"\0")
        debug(4, 1, *struct.pack("<H", pc), 0, 0, 0, 8, 0)
        for invalid in [(4, 0), (4, 17), (4, 1, 0, 0), (4, 1, 0, 0, 0, 0, 0, 3),
                        (4, 1, 0, 0, 6, 0, 0, 8, 0), (4, 2, 0, 0, 0, 0, 0, 0, 0, 8, 0)]:
            debug(*invalid, status=1)
        assert debug(5) == digest + bytes(16) + struct.pack("<H", pc)
        c.call(0x25, b"\1")
        assert debug(5)[32:36] == struct.pack("<BHB", 1, pc, 0) and total() == 7
        debug(3)
        assert struct.unpack_from("<I", debug(5), 36)[0] == 8
        debug(4)
        c.call(0x25, b"\1")
        assert total() == 10 and debug(5) == digest + bytes(16)
        c.close()


def check_deployment(binary, store):
    from tizi_image import package
    def build(extra="", op="n + 1", name="Station", source=b""):
        text = f"""PROGRAM main VAR {extra} n: INT := 1; out1 AT %QX0.0:BOOL; END_VAR
        n := {op}; out1 := n >= 3; END_PROGRAM CONFIGURATION C RESOURCE R ON PLC
        TASK fast(INTERVAL := T#10ms, PRIORITY := 0);
        PROGRAM first WITH fast : main; END_RESOURCE END_CONFIGURATION"""
        image, info = compile_st(text, project=name, resource_format=2)
        return package(image, info, source)

    def digest(data):
        return hashlib.sha256(data).digest()

    def stage(c, data, start=0, limit=None):
        assert c.call(0x46, struct.pack("<I", len(data)) + digest(data)) == struct.pack("<I", start)
        for off in range(start, limit or len(data), 256):
            c.call(0x47, struct.pack("<I", off) + data[off:off+256])

    def readback(c, slot):
        info = c.call(0x44, bytes([slot]))
        assert len(info) == 77
        size = struct.unpack_from("<I", info)[0]
        data = b"".join(c.call(0x45, struct.pack("<BI", slot, off)) for off in range(0, size, 272))
        assert digest(data) == info[16:48]
        return data

    source = b"<TiZiProject/>" + bytes(700)
    one = build(source=source)
    two = build("added:INT := 42;", source=source)
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        stage(c, one)
        c.call(0x48, b"\0" + digest(one))
        assert readback(c, 0) == one
        stage(c, two, limit=256)
        c.call(0x48, b"\1" + digest(two), status=1)
        c.call(0x47, bytes(5), status=1)
        c.close()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        c.call(0x25, b"\1")
        assert c.call(0x34)[16] == 0
        stage(c, two, start=256)
        assert c.call(0x48, b"\1" + digest(two)) == b"\1\0"
        assert struct.unpack_from("<Q", c.status(), 5)[0] == 1
        c.call(0x25, b"\1")
        assert c.call(0x34)[16] == 1
        assert readback(c, 1) == one and readback(c, 0) == two
        c.call(0x49, bytes(32), status=1)
        c.call(0x49, digest(one))
        assert readback(c, 0) == one and readback(c, 1) == two
        c.call(0x11, b"\1")
        c.call(0x49, digest(two), status=4)
        for bad in [two[:-1]+bytes([two[-1]^1]), build(name="Other")]:
            stage(c, bad)
            c.call(0x48, b"\1" + digest(bad), status=8)
            assert c.status()[0] == 1 and readback(c, 0) == one
        stage(c, two)
        c.call(0x48, b"\1" + digest(two))
        assert c.status()[0] == 1
        c.call(0x11, b"\0")
        fault = build(op="1 / 0")
        stage(c, fault)
        c.call(0x48, b"\0" + digest(fault))
        c.call(0x25, b"\1", status=9)
        history = c.call(0x4a, b"\0")
        assert len(history) == 56 and history[24] == 1
        c.close()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        assert c.call(0x4a, b"\0") == history
        c.call(0x49, digest(two))
        assert readback(c, 0) == two
        c.close()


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
        c.call(0x25, b"\2")
        check(c, 8, -3, 3)
        assert record.read_bytes() == saved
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


def check_large(binary, store):
    image, info = compile_st(Path(__file__).with_name("large.st").read_text())
    layout = info["memory"]["state"]["layout"]
    assert image[5] == 14 and info["state_bytes"] > 272
    digest = hashlib.sha256(image).digest()

    def read(c, advance=False, pc=None):
        request = c.call(0x37) if pc is None else c.call(0x3a, digest + struct.pack("<H", pc))
        size, = struct.unpack("<I", request)
        assert size == 52 + info["state_bytes"]
        if advance:
            c.call(0x25, b"\1")
        data = b"".join(c.call(0x33, struct.pack("<I", off)) for off in range(0, size, 272))
        assert len(data) == size and data[17:49] == digest
        tick, = struct.unpack_from("<Q", data)
        n, = struct.unpack_from("<i", data, 52 + layout["D"]["offset"] + 8*4)
        x, = struct.unpack_from("<f", data, 52 + layout["F"]["offset"] + 8*4)
        m = int(info["symbols"]["INST.HIGHBIT"][1][1:])
        bit = (data[52 + layout["extra_m"]["offset"] + m // 8 - 1] >> (m % 8)) & 1
        return tick, n, x, bit

    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        c.download(image, MODE)
        c.call(0x34, status=2)
        # Freeze a suspended image, finish the scan, then read the frozen pages.
        end = info["instructions"][-1]["end"]
        c.call(0x39, digest + struct.pack("<BH", 2, end))
        c.call(0x25, b"\1")
        assert read(c) == (0, 0, 0.0, 0)
        assert read(c, advance=True, pc=end) == (0, 1, 1.0, 1)
        c.call(0x39, digest + b"\2")
        # Force the live scan forward between freeze and page retrieval.
        assert read(c, advance=True) == (1, 1, 1.0, 1)
        assert read(c) == (2, 2, 2.0, 0)
        m = int(info["symbols"]["INST.HIGHBIT"][1][1:])
        # High M bits and numeric banks must survive paged snapshot assembly.
        for bank, index, value in [(15, m, b"\1"), (1, 8, struct.pack("<i", -12)), (3, 8, struct.pack("<f", 4.25))]:
            c.call(0x38, digest + bytes([2, bank, index]) + value)
        assert read(c) == (2, -12, 4.25, 1)
        for bank, index in [(15, m), (1, 8), (3, 8)]:
            c.call(0x38, digest + bytes([3, bank, index]))
        assert read(c) == (2, 2, 2.0, 0)
        for index in range(16):
            pairs = c.call(0x38, digest + bytes([2, 15, index, 1]))
            assert len(pairs) == (index+1)*2
        c.call(0x38, digest + bytes([2, 15, 16, 1]), status=1)
        assert len(c.call(0x38, digest + bytes([2, 15, 0, 0]))) == 32
        for index in range(16):
            c.call(0x38, digest + bytes([3, 15, index]))
        c.call(0x25, b"\1")
        saved = (store / "retain.bin").read_bytes()
        assert len(saved) == info["memory"]["retain"]["record_bytes"] == 482
        assert saved[:4] == b"TZR3"
        c.close()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        assert read(c) == (0, 3, 3.0, 1)
        c.call(0x25, b"\0")
        assert read(c) == (0, 0, 0.0, 0)
        c.close()


def check_wide(binary, store):
    image, info = compile_st(Path(__file__).with_name("wide.st").read_text())
    layout = info["memory"]["state"]["layout"]

    def values(client):
        frame = client.call(0x34)
        return tuple(struct.unpack_from("<" + fmt, frame, 52 + layout[bank]["offset"])[0]
                     for bank, fmt in (("LI", "q"), ("ULI", "Q"), ("LW", "Q"), ("LF", "d")))

    initial = (-4294967296, 2**64 - 1, 2**63, 4294967296.5)
    first = (-4294967297, 2**64 - 2, 1, 4294967297.5)
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        c.download(image, MODE)
        assert values(c) == initial
        c.call(0x25, bytes([1]))
        assert values(c) == first
        record = (store / "retain.bin").read_bytes()
        assert record[:4] == b"TZR4" and len(record) == info["memory"]["retain"]["record_bytes"]
        c.close()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        assert values(c) == first
        c.call(0x25, bytes([0]))
        assert values(c) == initial
        c.close()


def check_values(binary, store):
    source = Path(__file__).with_name("values.st").read_text()
    image, info = compile_st(source)
    layout = info["memory"]["state"]["layout"]

    def snapshot(client):
        frame = client.call(0x34)[52:]
        assert len(frame) == info["state_bytes"]
        index = int(info["symbols"]["INST.PHASE"][1][1:])
        phase, = struct.unpack_from("<h", frame, layout["W"]["offset"] + 2*index)
        length = frame[layout["USI"]["offset"]]
        text = bytearray()
        for slot in info["strings"]["INST.LABELTEXT"]["words"]:
            offset = layout["UDI"]["offset"] + 4*int(slot[3:])
            text.extend(frame[offset:offset+4][::-1])
        started, = struct.unpack_from("<q", frame, layout["LI"]["offset"])
        return phase, bytes(text[:length]), started

    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        c.download(image, MODE)
        assert snapshot(c) == (0, b"Idle", -1)
        c.call(0x25, bytes([1]))
        saved = snapshot(c)
        assert saved == (1, b"Run", 1709210096789)
        c.close()
    with server(binary, store) as (_, port):
        c = tcp(port)
        c.hello()
        assert snapshot(c) == saved
        c.call(0x25, bytes([1]))
        assert snapshot(c) == (2, b"Done", saved[2])
        changed, _ = compile_st(source.replace("(Idle, Busy, Done)", "(Idle, Done, Busy)"))
        c.download(changed, MODE)
        assert snapshot(c) == (0, b"Idle", -1)
        c.close()


def run(binary, root):
    check_edits(binary, root / "edits")
    check_values(binary, root / "values")
    check_wide(binary, root / "wide")
    check_large(binary, root / "large")
    source = (ROOT / "runtime/examples/latch.tzil").read_text()
    image = assemble(source)
    branch = assemble((ROOT / "runtime/examples/branch.tzil").read_text())
    assert len(image) == 43
    for invalid in ("LD I0\nST I0\nEND", "LD I0", "END", source + "NOT",
                    "LD I0\nTON T0 1\nTON T0 2\nEND", "LD I0\nTON T32 0\nEND",
                    "LD I0\n" + "NOT\n" * 65536 + "END"):
        try:
            assemble(invalid)
        except ValueError:
            continue
        raise AssertionError(invalid)
    check_deployment(binary, root / "deploy")
    check_retain(binary, root / "retain")
    store = root / "installed"
    with server(binary, store) as (_, port):
        c = tcp(port)
        hello, caps = c.hello(), c.call(0x13)
        assert len(hello) == len(caps) == 16 and hello[0] & MODE and caps[5] & 0x18 == 0x18
        assert struct.unpack_from("<I", hello, 3)[0] == 1048576
        limits = struct.pack("<BBBBII", 1, 1, 1, 18, 65536, 8192)
        assert c.call(0x36) == limits and c.status()[0] == 4
        c.call(0x36, b"x", status=1)
        assert c.call(0x3b) == struct.pack("<H5B", 0x8001, 1, 1, 2, 1, 6) + struct.pack("<H5B", 0x8002, 1, 131, 2, 1, 0) + struct.pack("<H5B", 0x8003, 1, 130, 2, 1, 0)
        c.call(0x3b, b"x", status=1)
        filtered = assemble("LD I0\nTZ_DI_FILTER DEB 20\nST Q0\nEND")
        c.download(filtered, MODE)
        for expected in (0, 0, 1):
            c.call(0x25, bytes([1]))
            assert c.call(0x12)[1] == expected
        # A non-Qt client can omit negotiation. Reject the mismatched ABI
        # even with valid CRCs and keep the installed program recoverable.
        bad = bytearray(filtered)
        bad[75] = 2
        struct.pack_into("<I", bad, len(bad)-4, zlib.crc32(bad[:-4]))
        c.call(0x40, struct.pack("<BII", MODE, len(bad), zlib.crc32(bad)))
        c.call(0x41, bytes(4) + bad)
        c.call(0x42, status=8)
        assert (store / "program.bin").read_bytes() == filtered
        c.call(0x40, struct.pack("<BII", 9, 43, 0), status=2)
        c.call(0x40, struct.pack("<BII", MODE, 65537, 0), status=10)
        for n in (-1, -2147483648):
            shift = assemble(f"LD DINT:{n}\nST D0\nLD DWORD:1\nROR D0\nEND")
            c.download(shift, MODE)
            c.call(0x25, b"\1", status=9)
            assert c.call(0x35) == hashlib.sha256(shift).digest() + struct.pack("<BHiB", 5, 14, n, 32)
            assert c.call(0x12)[1] == 0
            c.call(0x25, b"\0")
            c.call(0x35, status=1)
        # Maximum-size image exercises multiple frames and initial memory.
        full = assemble("LD M0\n" + "NOT\n" * 65459 + "ST Q0\nEND", 25, 0)
        assert len(full) == 65536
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
        # A stuck scan should leave the worker available for inspection and reset.
        for source, reason, pc in (("LD I0\nST Q0\nLOOP\nEND_LOOP\nEND", 6, 7),
                                   ("LD I0\nST Q0\nLDN I0\nCHECK_STEP\nEND", 8, 6)):
            stuck = assemble(source)
            c.download(stuck, MODE)
            c.call(0x25, b"\1", status=9)
            assert c.status()[0] == 3 and c.call(0x12)[1] == 0
            c.call(0x34, status=9)
            assert c.call(0x35) == hashlib.sha256(stuck).digest() + struct.pack("<BH", reason, pc)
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
