"""Assemble each example once, then compare native and Cortex-M0 VM traces."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parents[1]
sys.path.insert(0, str(RUNTIME.parent / "tools"))
from tizi_resource import assemble


def array(data):
    return "{" + ",".join(str(b) for b in data) + "}"


def compare(native, tmp, compiler="arm-none-eabi-gcc", emulator="qemu-system-arm"):
    inputs = [0, 2, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 3, 0, 1, 1] * 8
    first = 2**32 - 35
    trace = "".join(f"{(first + i*10) % 2**32} {v}\n" for i, v in enumerate(inputs))
    lines = [f"static const uint8_t inputs[] = {array(inputs)};",
             f"static const uint32_t first_ms = {first}u;"]
    cases = []
    for k, path in enumerate(sorted((RUNTIME / "examples").glob("*.tzil"))):
        blob = assemble(path.read_text())
        resource = tmp / path.with_suffix(".tzr").name
        resource.write_bytes(blob)
        result = subprocess.run([native, resource], input=trace, text=True, capture_output=True,
                                check=True, timeout=5)
        expected = bytes(map(int, result.stdout.split()))
        assert len(expected) == len(inputs)
        lines.append(f"static const uint8_t image{k}[] = {array(blob)};")
        cases.append(f"{{image{k},sizeof image{k},{array(expected)}}}")
    lines.append("static const struct { const uint8_t *image; size_t size;"
                 " uint8_t expected[sizeof inputs]; } cases[] = {" + ",".join(cases) + "};")
    (tmp / "cases.h").write_text("\n".join(lines))
    elf = tmp / "trace.elf"
    subprocess.run([compiler, "-mcpu=cortex-m0", "-mthumb", "-Os", "-std=c11",
                    "-ffreestanding", "-ffunction-sections", "-Wl,--gc-sections", "-nostdlib",
                    "-I", RUNTIME / "include", "-I", tmp, "-T", HERE / "trace.ld",
                    HERE / "trace.c", RUNTIME / "core/resource.c", RUNTIME / "app/libutil.c",
                    "-lgcc", "-o", elf], check=True)
    emu = subprocess.run([emulator, "-M", "microbit", "-nographic",
                          "-semihosting-config", "enable=on,target=native", "-kernel", elf],
                         check=True, timeout=10, capture_output=True, text=True)
    assert "verified all outputs" in emu.stderr, emu
    print(f"{len(cases)} resources, {len(inputs)} scans each")
    print(emu.stderr.replace("\0", ""), end="")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        compare(Path(sys.argv[1]).resolve(), Path(directory), *sys.argv[2:])
