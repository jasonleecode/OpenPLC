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


def migration(info, project):
    """Stable, typed identities for named storage only. Never copy VM-private bytes."""
    from tizi_resource import BANKS, bank_name
    rows, seen = [], set()
    readonly = set(info.get("read_only", []))
    def add(name, kind, address):
        bank = bank_name(address)
        if bank not in (*BANKS, "M") or len(address) == len(bank) or address in seen:
            return
        seen.add(address)
        key = hashlib.sha256((name.upper() + "\0" + kind).encode()).digest()[:16]
        rows.append(key + bytes([(*BANKS, "M").index(bank), int(address[len(bank):])]))
    tasks = info.get("tasks", [])
    multiple = len({t["resource"] for t in tasks}) > 1
    for task in tasks:
        # Preserve startup/event latches and countdowns only for identical schedules.
        label = "$TASK." + (task["resource"] + "." if multiple else "") + task["name"]
        if label in info["symbols"]:
            kind, address = info["symbols"][label]
            signature = (kind, task["resource"], task.get("trigger"), task.get("event"),
                         task["period_ms"], info["period_ms"])
            add(label, str(signature), address)
    for name, (kind, address) in sorted(info["symbols"].items()):
        if name in readonly or "$" in name or any(x.startswith(("TIZI_", "_AUTOVAR")) for x in name.split(".")):
            continue
        if kind in info.get("enums", {}):
            kind += str(info["enums"][kind])
        text = info.get("strings", {}).get(name)
        if text:
            kind += str(text["capacity"])
            for i, word in enumerate(text["words"]):
                add(name + f".$DATA{i}", kind, word)
        add(name, kind, address)
    return dict(project=hashlib.sha256((project or info["program"]).encode()).hexdigest()[:32],
                rows=b"".join(sorted(rows)).hex())


def package(image, info, source=b""):
    if hashlib.sha256(image).hexdigest() != info["sha256"]:
        raise ValueError("image and map do not match")
    rows = bytes.fromhex(info["migration"]["rows"])
    header = struct.pack("<4sIII", b"TZDP", len(image), len(rows)//18, len(source))
    data = header + bytes.fromhex(info["migration"]["project"]) + image + rows + source
    if len(data)+4 > 2*1024*1024:
        raise ValueError("deployment exceeds 2 MiB")
    return data + struct.pack("<I", zlib.crc32(data))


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
