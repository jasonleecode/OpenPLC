"""Compare the editor's UCODE images with native and WASI builds of the same IEC source."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / 'editor/tools'
MATIEC = TOOLS / ('matiec_mac' if sys.platform == 'darwin' else 'matiec_linux')
SDK = Path(os.environ.get('WASI_SDK_DIR') or TOOLS / 'wasm/wasi-sdk')
PROJECTS = [
    ('loops', 'MAIN', 'MAIN_INSTANCE', None, 'IDX TOTAL STRIDE VALID'),
    ('values', 'MAIN', 'INST', None, 'PHASE ACTIVE VALID FINISHED TOTAL IDX'),
    ('plcc', 'PLC_PRG', 'PLC_TASK_INSTANCE', 'RESET', 'CNT1 CNT2 CNT3 CNT4 CNT5 AVCNT'),
    ('traffic', 'MAIN_PROGRAM', 'MAIN_INSTANCE', 'SWITCHBUTTON',
     'REDLIGHT ORANGELIGHT GREENLIGHT PEDESTRIANREDLIGHT PEDESTRIANGREENLIGHT'),
]
WASI_RUNNER = """
const { WASI } = require('node:wasi');
const wasi = new WASI({ version: 'preview1' });
const mod = new WebAssembly.Module(require('node:fs').readFileSync('trace.wasm'));
wasi.start(new WebAssembly.Instance(mod, { wasi_snapshot_preview1: wasi.wasiImport }));
"""


def compare(folder, name, typename, instance, button, ports):
    meta = json.loads((folder / (name + '.map.json')).read_text())
    layout = meta['memory']['state']['layout']
    period = meta['period_ms']

    def address(key):
        kind, slot = meta['symbols'][instance + '.' + key]
        n = int(slot[1:])
        if kind in meta.get('enums', {}) or kind == 'INT':
            return f"(int16_t)tz_u16(state + {layout['W']['offset'] + 2*n})"
        if kind == 'REAL':
            return f"read_real(state + {layout['F']['offset'] + 4*n})"
        if kind == 'BOOL' and slot.startswith('Q'):
            return 0, 1 << n
        assert kind == 'BOOL' and slot.startswith('M')
        offset = 1 if n < 8 else layout['extra_m']['offset'] + n//8 - 1
        return offset, 1 << (n % 8)

    vm_input = native_input = ""
    if button:
        offset, mask = address(button)
        vm_input = f"if (pressed) state[{offset}] |= {mask}; else state[{offset}] &= ~{mask};"
        native_input = f"V({button}) = pressed;"
    fields = ports.split()
    values = []
    for field in fields:
        value = address(field)
        if isinstance(value, tuple):
            value = f'!!(state[{value[0]}] & {value[1]})'
        values.append(value)

    def trace_line(args):
        fmt = ' '.join(['%.9g'] * len(args))
        return 'printf("' + fmt + '\\n", ' + ', '.join('(double)' + x for x in args) + ');'

    code = f'''#include <stdio.h>
#ifdef VM
#include "tizi_resource.h"
#include "tizi_wire.h"
#include <string.h>
static uint8_t image[TZ_RESOURCE_MAX_IMAGE], state[TZ_RESOURCE_MAX_STATE];
static float read_real(const uint8_t *p) {{
    uint32_t bits = tz_u32(p);
    float result;
    memcpy(&result, &bits, sizeof(result));
    return result;
}}
#else
#include "iec_std_lib.h"
#include "POUS.h"
TIME __CURRENT_TIME;
BOOL __DEBUG = 0;
extern {typename} RESOURCE1__{instance};
extern void config_init__(void);
extern void config_run__(unsigned long);
#define V(n) RESOURCE1__{instance}.n.value
#endif
int main(void) {{
#ifdef VM
    TzResource vm;
    FILE *f = fopen("image.tzr", "rb");
    if (!f) return 1;
    size_t n = fread(image, 1, sizeof image, f);
    fclose(f);
    if (tz_resource_load(&vm, image, n, 8, 8, state, sizeof state)) return 2;
#else
    config_init__();
#endif
    for (int i = 0; i < 500; ++i) {{
        int pressed = i >= 13 && i < 422;
#ifdef VM
        {vm_input}
        uint8_t out;
        if (!tz_resource_scan(&vm, i*{period}, 0, &out)) return 3;
        {trace_line(values)}
#else
        __CURRENT_TIME.tv_sec = i*{period}/1000;
        __CURRENT_TIME.tv_nsec = (i*{period}%1000)*1000000;
        {native_input}
        config_run__(i);
        {trace_line(['V(' + f + ')' for f in fields])}
#endif
    }}
    return 0;
}}
'''
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / 'trace.c').write_text(code)
        shutil.copyfile(folder / (name + '.tzr'), work / 'image.tzr')

        def run(*args):
            return subprocess.check_output(args, cwd=work, text=True, timeout=60).splitlines()

        source = folder / (name + '.st')
        if name == 'loops':
            source = folder / 'loops.matiec.st'
        if name in ('values', 'loops'):
            # matiec omits bounded strings. This fixture stays within 16 bytes.
            # Map local test I/O to ordinary variables. Hold stays false for finite scans.
            text = source.read_text().replace('STRING[16]', 'STRING')
            text = text.replace(' AT %IX0.0', '')
            for bit in range(3):
                text = text.replace(f' AT %QX0.{bit}', '')
            source = work / 'reference.st'
            source.write_text(text)
        run(MATIEC / 'iec2c', '-p', '-i', '-I', MATIEC / 'lib', '-T', work, source)
        run('cc', '-DVM', '-I', ROOT / 'runtime/include', 'trace.c', ROOT / 'runtime/core/resource.c',
            '-lm', '-o', 'vm')
        vm = run('./vm')
        assert len(vm) == 500
        sources = ['-w', '-I', MATIEC / 'lib/C', 'trace.c', 'config.c', 'resource1.c', '-lm', '-o']
        run('cc', *sources, 'native')
        references = {'native': run('./native')}
        if shutil.which('node') and (SDK / 'bin/clang').exists():
            run(SDK / 'bin/clang', *sources, 'trace.wasm')
            references['WASI'] = run('node', '--no-warnings', '-e', WASI_RUNNER)
        else:
            print('Skipping optional WASI comparison (requires Node.js and WASI SDK)')
        for target, rows in references.items():
            assert len(rows) == len(vm), (name, target, len(rows))
            for i, (a, b) in enumerate(zip(vm, rows)):
                assert a == b, (name, target, i, fields, a, b)
            print(f'{name}: UCODE and matiec/{target} agree for {len(vm)} scans')


if __name__ == '__main__':
    for project in PROJECTS:
        compare(Path(sys.argv[1]).resolve(), *project)
