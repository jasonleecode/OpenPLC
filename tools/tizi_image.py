"""Resource v2: fixed header, typed sections, outer CRC and an intact v1 payload."""
import argparse
import hashlib
import struct
import zlib
from pathlib import Path

BUILD, TASKS, PAYLOAD = 1, 2, 3


def validate(blob):
    if (len(blob) < 24 or len(blob) > 65536 or blob[:4] != b"TZRS" or
            struct.unpack_from("<I", blob, 8)[0] != len(blob) or
            zlib.crc32(blob[:-4]) != struct.unpack_from("<I", blob, len(blob)-4)[0]):
        raise ValueError("invalid resource header or CRC")


def section(kind, data):
    return struct.pack("<HI", kind, len(data)) + data


def upgrade(blob, tasks=(), source=b""):
    validate(blob)
    if blob[4] == 2:
        unpack(blob)
        return blob
    if blob[4] != 1:
        raise ValueError("unsupported resource format")
    table = bytearray()
    for task in tasks:
        if "start" not in task:
            if task.get("watchdog_ms"):
                raise ValueError("watchdog requires executable instructions")
            continue
        table.extend(struct.pack("<HHII", task["start"], task["end"], task["period_ms"], task.get("watchdog_ms", 0)))
    if len(table) > 12*64:
        raise ValueError("resource v2 supports up to 64 tasks")
    identity = hashlib.sha256(blob + table + source).digest()
    result = bytearray(blob[:20] + section(BUILD, identity) + section(TASKS, table) + section(PAYLOAD, blob))
    result[4] = 2
    struct.pack_into("<I", result, 8, len(result)+4)
    if len(result)+4 > 65536:
        raise ValueError("resource v2 exceeds format capacity")
    return bytes(result) + struct.pack("<I", zlib.crc32(result))


def unpack(blob):
    validate(blob)
    if blob[4] != 2:
        raise ValueError("expected resource v2")
    pos, sections = 20, {}
    for expected in (BUILD, TASKS, PAYLOAD):
        if pos + 6 > len(blob)-4:
            raise ValueError("missing section")
        kind, size = struct.unpack_from("<HI", blob, pos)
        pos += 6
        if kind != expected or pos+size > len(blob)-4:
            raise ValueError("invalid section")
        sections[kind] = blob[pos:pos+size]
        pos += size
    inner = sections[PAYLOAD]
    validate(inner)
    table = sections[TASKS]
    if (pos != len(blob)-4 or len(sections[BUILD]) != 32 or len(table)%12 or len(table)>768 or
            inner[4] != 1 or inner[5:8] != blob[5:8] or inner[12:20] != blob[12:20]):
        raise ValueError("inconsistent sections")
    previous = 0
    for first, end, period, _ in struct.iter_unpack("<HHII", table):
        if first < previous or end <= first or end >= len(inner) or not period:
            raise ValueError("invalid task range")
        previous = end
    return sections


def downgrade(blob):
    sections = unpack(blob)
    if any(row[3] for row in struct.iter_unpack("<HHII", sections[TASKS])):
        raise ValueError("cannot remove task watchdogs")
    return sections[PAYLOAD]


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--format", choices=(1, 2), type=int, default=2)
    args = cli.parse_args()
    result = (upgrade if args.format == 2 else downgrade)(args.source.read_bytes())
    with args.output.open("xb") as stream:
        stream.write(result)
