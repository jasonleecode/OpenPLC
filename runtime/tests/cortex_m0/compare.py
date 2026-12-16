"""Assemble each example once, then compare native and Cortex-M0 VM traces."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parents[1]
sys.path.insert(0, str(RUNTIME.parent / "tools"))
from tizi_resource import assemble, FIRMWARE
from tizi_ucode import compile_st


def array(data):
    return "{" + ",".join(str(b) for b in data) + "}"


def compare(native, tmp, compiler="arm-none-eabi-gcc", emulator="qemu-system-arm"):
    inputs = [0, 2, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 3, 0, 1, 1] * 8
    inputs[16:24] = [8, 2, 2, 0, 3, 4, 12, 1]
    inputs[32:48] = range(16)
    inputs[48:64] = [16, 17, 49, 51, 35, 16, 18, 50, 48, 17, 17, 33, 0, 63, 16, 32]
    first = 2**32 - 35
    trace = "".join(f"{(first + i*10) % 2**32} {v}\n" for i, v in enumerate(inputs))
    lines = [f"static const uint8_t inputs[] FIXTURE = {array(inputs)};",
             f"static const uint32_t first_ms = {first}u;"]
    cases = []
    paths = sorted((RUNTIME / "examples").glob("*.tzil"))
    paths.extend(HERE.parent / name for name in ("bistable.st", "functions.st", "mux.st", "repeated.st", "real.st", "math.st", "bits.st", "retain.st", "shifts.st", "mod.st", "integers.st", "scheduled.st", "large.st", "wide.st", "compound.st", "values.st", "loops.st", "firmware.st", "modern.st"))
    for k, path in enumerate(paths):
        source = path.read_text()
        if path.suffix == ".st":
            modern = path.name == "modern.st"
            blob, _ = compile_st(source, di=8, do=8, firmware=FIRMWARE,
                                 resource_format=2 if modern else 1, optimize=modern)
            if modern:
                assert blob[4:6] == bytes([2, 18])
        else:
            blob = assemble(source)
        resource = tmp / path.with_suffix(".tzr").name
        resource.write_bytes(blob)
        option = "--warm-trace" if path.name in ("retain.st", "integers.st", "large.st", "wide.st", "compound.st", "values.st") else "--state-crc"
        result = subprocess.run([native, resource, option], input=trace, text=True, capture_output=True,
                                check=True, timeout=5)
        expected, state_crc = zip(*(map(int, row.split()) for row in result.stdout.splitlines()))
        assert len(expected) == len(inputs)
        if path.name == "modern.st":
            plain = tmp / "unoptimized.tzr"
            plain.write_bytes(compile_st(source, di=8, do=8, firmware=FIRMWARE, resource_format=2)[0])
            baseline = subprocess.run([native, plain, option], input=trace, text=True,
                                      capture_output=True, check=True, timeout=5)
            # Optimized programs have different scratch slots. Compare visible outputs
            # across builds and the full state CRC across platforms for each image.
            assert tuple(int(row.split()[0]) for row in baseline.stdout.splitlines()) == expected
            count, previous = 1, False
            for sample, actual in zip(inputs, expected):
                fire = bool(sample & 1)
                count += int(fire and not previous)
                assert actual == 2 + (2 <= count <= 9)
                previous = fire
        lines.append(f"static const uint8_t image{k}[] FIXTURE = {array(blob)};")
        cases.append(f"{{image{k},sizeof image{k},{array(expected)},{array(state_crc)}}}")
    lines.append("static const struct { const uint8_t *image; size_t size;"
                 " uint8_t expected[sizeof inputs]; uint32_t state_crc[sizeof inputs]; } cases[] FIXTURE = {" + ",".join(cases) + "};")
    (tmp / "cases.h").write_text("\n".join(lines))
    print(f"{len(cases)} resources, {len(inputs)} scans each")
    for math_enabled in (False, True):
        run_cortex(tmp, compiler, emulator, math_enabled)


def run_cortex(tmp, compiler, emulator, math_enabled):
    elf = tmp / "trace.elf"
    options = [] if math_enabled else ["-DTZ_RESOURCE_NO_MATH"]
    libraries = ["-lm"] if math_enabled else []
    subprocess.run([compiler, *options, "-mcpu=cortex-m0", "-mthumb", "-Os", "-std=c11",
                    "-ffreestanding", "-ffunction-sections", "-Wl,--gc-sections", "-nostdlib",
                    "-I", RUNTIME / "include", "-I", tmp, "-T", HERE / "trace.ld",
                    HERE / "trace.c", RUNTIME / "platforms/mcu/mcu.c", RUNTIME / "core/resource.c", RUNTIME / "app/libutil.c",
                    *libraries, "-lgcc", "-o", elf], check=True)
    emu = subprocess.run([emulator, "-M", "microbit", "-nographic",
                          "-semihosting-config", "enable=on,target=native", "-kernel", elf],
                         check=True, timeout=10, capture_output=True, text=True)
    assert "verified all outputs" in emu.stderr, emu
    print("Full VM" if math_enabled else "Compact VM (v7-v18 rejected)")
    print(emu.stderr.replace("\0", ""), end="")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        compare(Path(sys.argv[1]).resolve(), Path(directory), *sys.argv[2:])
