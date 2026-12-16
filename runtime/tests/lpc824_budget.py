"""Link-only size estimates for the current LPC824 adapter plus Resource VM roots.

All products use a temporary directory. The expanded linker map is a measuring
instrument, never a partition proposal or a deployable firmware.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CPU = ["-mcpu=cortex-m0plus", "-mthumb", "-mfloat-abi=soft"]
FLASH, RAM, STACK = 16 * 1024, 4096, 1024


def measure(work):
    def run(*args):
        result = subprocess.run(args, cwd=work, text=True, capture_output=True)
        if result.returncode:
            raise RuntimeError(result.stderr[-2400:])
        return result.stdout.strip()

    for name in ("makefile", "app", "core", "bsp", "include", "platforms", "shared_interface.h"):
        (work / name).symlink_to(ROOT / name)
    print(run("arm-none-eabi-gcc", "-dumpfullversion"))
    run("make", "-j4", "firmware.elf")
    objects = sorted((work / "build").rglob("*.o"))
    script = (work / "bsp/include/lpc824.ld").read_text()
    assert "len = 16K" in script and "len = 4K" in script and "__stack_size__ = 1024" in script
    (work / "measure.ld").write_text(script.replace("len = 16K", "len = 128K").replace("len = 4K", "len = 16K"))

    def report(name, elf):
        text, data, bss = map(int, run("arm-none-eabi-size", elf).splitlines()[-1].split()[:3])
        print(f"{name:25} Flash {text+data:5} (free {FLASH-text-data:+6})   "
              f"static RAM {data+bss:4} (free after stack {RAM-STACK-data-bss:+5})")

    report("NCC", "firmware.elf")
    # Standalone library roots without NCC, board startup, GPIO or protocol.
    (work / "board.c").write_text('#include "tizi_mcu.h"\nTzMcu board;\n')
    run("arm-none-eabi-gcc", *CPU, "-Os", "-ffreestanding", "-ffunction-sections",
        "-DTZ_RESOURCE_NO_MATH", "-Iinclude", "-nostdlib", "-Wl,--gc-sections",
        "-Wl,-e,tz_mcu_start", "-Wl,-u,board", "-Wl,-u,tz_mcu_load", "-Wl,-u,tz_mcu_poll",
        "board.c", "platforms/mcu/mcu.c", "core/resource.c", "app/libutil.c", "-lgcc", "-o", "mcu.elf")
    report("MCU v6 library only", "mcu.elf")
    for compact in (True, False):
        for edits in (False, True):
            roots = ["tz_resource_load", "tz_resource_scan_limited", "tz_resource_reset"]
            # Reserve a legacy state buffer even for the full VM, for comparable minimums.
            reserved = '#include "tizi_resource.h"\nTzResource vm;\nuint8_t state[134];\n'
            if not compact:
                reserved += 'int *__errno(void) { static int value; return &value; }\n'
            if edits:
                reserved += 'TzForces forces;\n'
                roots += ["tz_resource_edit", "tz_resource_debug_state"]
            (work / "reserve.c").write_text(reserved)
            run("arm-none-eabi-gcc", *CPU, "-Os", "-ffreestanding", "-ffunction-sections",
                "-Iinclude", "-nostdlib", "-Wl,--gc-sections", "-Tmeasure.ld",
                *["-Wl,-u," + name for name in roots + ["vm", "state"] + (["forces"] if edits else [])],
                *objects, "reserve.c", "core/resource.c",
                *(["-DTZ_RESOURCE_NO_MATH"] if compact else ["-lm"]), "-lgcc", "-o", "estimate.elf")
            report("NCC + " + ("v6" if compact else "v18") + (" + edits" if edits else ""), "estimate.elf")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="tizi-lpc-budget-") as tmp:
        measure(Path(tmp))
