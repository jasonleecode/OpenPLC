"""Linux loopback + PTY interoperability with a live UCODE scan."""
import os
from pathlib import Path
import re
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from tizi_resource import FIRMWARE
from tizi_ucode import compile_st

SOURCE = """PROGRAM P
VAR motor AT %QX0.0:BOOL; sensor AT %IX0.0:BOOL; f:TZ_IO_WORD; v:DINT; END_VAR
f(CHANNEL := 0, VALUE := v); v := f.OUT; motor := sensor AND f.valid;
END_PROGRAM CONFIGURATION C RESOURCE R ON PLC
TASK fast(INTERVAL := T#10ms, PRIORITY := 1);
PROGRAM inst WITH fast : P; END_RESOURCE END_CONFIGURATION"""


def tcp(hexdata):
    payload = bytes.fromhex(hexdata)
    return struct.pack(">HHHB", 32, 0, len(payload)+1, 1) + payload


def check(directory, writable):
    master, slave = os.openpty()
    path = Path(directory) / "io.tzr"
    path.write_bytes(compile_st(SOURCE, firmware=FIRMWARE, optimize=writable, resource_format=2)[0])
    args = [sys.argv[1], "--port", "0", "--store", directory, "--mode", "UCODE",
            "--metrics", "--autostart", "--image", path, "--modbus-port", "0", "--modbus-rtu",
            os.ttyname(slave)]
    with subprocess.Popen(args + (["--modbus-write"] if writable else []),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
        try:
            assert p.stdout.readline(), p.stderr.read()
            port = int(re.search(rb"127.0.0.1:(\d+)", p.stderr.readline())[1])
            with socket.create_connection(("127.0.0.1", port), 2) as s, s.makefile("rb") as stream:
                def exchange(request, reply):
                    s.sendall(tcp(request))
                    expected = tcp(reply)
                    actual = stream.read(len(expected))
                    assert actual == expected, (actual.hex(), expected.hex())

                if not writable:
                    exchange("0600001234", "8601")
                    exchange("050000ff00", "8501")
                    return
                exchange("0600001234", "0600001234")
                exchange("050000ff00", "050000ff00")
                time.sleep(.08)
                exchange("0200000004", "020101")
                exchange("0400000001", "04021234")
                exchange("100000000204ffff0001", "1000000002")
                exchange("0f00000004010a", "0f00000004")
                exchange("1000000002041234", "9003")
                exchange("03000f0002", "8302")
                exchange("0500000011", "8503")
                data = tcp("0100000004") + tcp("0300000002")
                s.sendall(data[:3])
                time.sleep(.01)
                s.sendall(data[3:])
                reply = tcp("01010a") + tcp("0304ffff0001")
                assert stream.read(len(reply)) == reply
                # Standard RTU frames, including bad CRC, broadcast and echo.
                for frame in ("0106000000030000", "000600000003c81a"):
                    os.write(master, bytes.fromhex(frame))
                    assert not select.select([master], [], [], .04)[0]
                exchange("0300000001", "03020003")
                echo = bytes.fromhex("010600010003980b")
                os.write(master, echo)
                assert select.select([master], [], [], 1)[0]
                assert os.read(master, 256) == echo
                exchange("0300010001", "03020003")
        finally:
            os.close(master)
            os.close(slave)
            p.terminate()
            p.wait(3)
            if writable and not sys.exc_info()[0]:
                metrics = p.stderr.read().decode()
                print(metrics.strip())
                stats = dict(re.findall(r"(\w+)=(\d+)", metrics))
                assert int(stats["scans"]) >= 2 and int(stats["period_us"]) > 0
                assert int(stats["max_duration_us"]) > 0 and stats["task_timeouts"] == "0"


for enabled in (False, True):
    with tempfile.TemporaryDirectory() as tmp:
        check(tmp, enabled)
