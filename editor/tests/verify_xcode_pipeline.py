#!/usr/bin/env python3
"""Verify the editor's actual XCODE Build path and production WAMR engine."""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[2]
EDITOR = REPO / 'editor'
SDK = Path(os.environ.get('WASI_SDK_DIR', EDITOR/'tools/wasm/wasi-sdk'))
WAMR = Path(os.environ.get('WAMR_DIR', os.environ.get('WAMR_LINUX_DIR', EDITOR/'tools/wasm_linux')))

def main():
    for tool in (SDK/'bin/clang', WAMR/'lib/libiwasm.a', WAMR/'include/wasm_export.h'):
        if not tool.is_file():
            print(f'SKIP XCODE: missing {tool}. Run python3 editor/tools/install_wasi_sdk.py', file=sys.stderr)
            return 1 if os.environ.get('REQUIRE_XCODE_TOOLS') == '1' else 77
    subprocess.run([str(SDK/'bin/clang'), '--version'], check=True, stdout=subprocess.DEVNULL)
    binary = os.environ.get('TIZI_TEST_BIN')
    if not binary:
        build = Path(os.environ.get('TIZI_TEST_BUILD_DIR', EDITOR/'build'))
        args=['cmake','-S',str(EDITOR),'-B',str(build),'-DTIZI_BUILD_TESTS=ON']
        qt=os.environ.get('QT_ROOT')
        if not qt and (Path.home()/'Qt/6.5.3/gcc_64').exists(): qt=str(Path.home()/'Qt/6.5.3/gcc_64')
        if qt: args+=['-DCMAKE_PREFIX_PATH='+qt]
        subprocess.run(args, check=True)
        subprocess.run(['cmake','--build',str(build),'--target','TiZiPersistenceTests','--parallel','4'],check=True)
        binary=str(build/'TiZiPersistenceTests')
    output=Path(tempfile.mkdtemp(prefix='tizi-xcode-'))
    print('Artifacts:',output,flush=True)
    env=dict(os.environ,QT_QPA_PLATFORM='offscreen',WASI_SDK_DIR=str(SDK),WAMR_DIR=str(WAMR),TIZI_XCODE_OUTPUT=str(output))
    if len(sys.argv)>1: env['TIZI_XCODE_PROJECT']=str(Path(sys.argv[1]).resolve())
    def run(args,log,**kwargs):
        p=subprocess.run([str(a) for a in args],capture_output=True,text=True,timeout=180,**kwargs)
        (output/log).write_text(p.stdout+p.stderr)
        if p.returncode: raise RuntimeError(f'{log}: exit {p.returncode}\n{p.stdout}\n{p.stderr}')
    run([binary,'xcodeBuild'],'editor-build.log',env=env)
    run([binary,'smartSimBackends'],'smartsim.log',env=dict(env,TIZI_SMARTSIM_OUTPUT=str(output/'smartsim')))
    artifacts=json.loads((output/'artifacts.json').read_text())
    native=output/'runtime_test'
    common=['cc','-std=c11','-Wall','-Wextra','-Werror','-DXCODE_MODE','-I'+str(REPO/'runtime'),'-I'+str(WAMR/'include'),str(EDITOR/'tests/xcode_runtime_test.c'),str(REPO/'runtime/app/xcode_runner.c'),str(WAMR/'lib/libiwasm.a'),'-lm','-ldl','-lpthread']
    run(common+['-o',native],'runtime-build.log')
    results={}
    for name,path in artifacts.items():
        src=Path(path); destination=output/name;shutil.copytree(src,destination)
        image=destination/'plc_program.xcode.bin'; wasm=destination/'plc_program.wasm'
        data=image.read_bytes(); payload=wasm.read_bytes()
        assert payload[:8]==b'\0asm\x01\0\0\0'
        assert struct.unpack('<II',data[:8])==(0x57415300,len(payload)) and data[8:]==payload
        run([native,image,'io' if name=='IO' else 'scan'],name+'-runtime.log')
        results[name]={'image_bytes':len(data),'production_engine':'PASS (3 reloads x 100 scans)'}
    # Missing exports, wrong signature, traps and insufficient memory are hard failures,
    # followed by clean shutdown/reload rather than keeping a broken online instance.
    for name,code,mode in [
        ('wrong-signature','void plc_init(void) {} void plc_run(double x) {}','reject'),
        ('trap','void plc_init(void) {} void plc_run(unsigned x) {__builtin_trap();}','trap'),
        ('missing-export','void plc_init(void) {}','reject'),
        ('bad-io','__attribute__((import_module("tizi"),import_name("get_di"))) int get_di(int); void plc_init(void) {} void plc_run(unsigned x) {get_di(99);}','trap')]:
        c=output/(name+'.c');c.write_text(code);wasm=output/(name+'.wasm')
        flags=['-Wl,--export=plc_init']+([] if name=='missing-export' else ['-Wl,--export=plc_run'])
        run([SDK/'bin/clang',c,'-O2','-nostdlib','-Wl,--no-entry',*flags,'-o',wasm],name+'-build.log')
        payload=wasm.read_bytes();image=output/(name+'.bin');image.write_bytes(struct.pack('<II',0x57415300,len(payload))+payload)
        run([native,image,mode],name+'-runtime.log')
    # SmartSim must reject a release image without debug exports, and stop reporting
    # successful scans after a WASM trap. Reset reloads a clean module instance.
    host=output/'smartsim/.tizi_sim/SmartSim_XCODE/XCODE/smart_sim_wasm_host'
    p=subprocess.run([str(host),str(output/'ST/plc_program.xcode.bin')],capture_output=True,text=True,timeout=10)
    (output/'smartsim-missing-debug.log').write_text(p.stdout+p.stderr)
    assert p.returncode==1 and 'Missing or incompatible SmartSim debug exports' in p.stdout
    source=output/'debug-trap.c'
    source.write_text("""
        void plc_init(void) {} void plc_run(unsigned ms) {__builtin_trap();}
        unsigned tizi_debug_count(void) {return 1;}
        unsigned tizi_debug_interval(void) {return 10;}
        const char *tizi_debug_name(unsigned i) {return "main.COUNT";}
        unsigned tizi_debug_type(unsigned i) {return 2;}
        unsigned tizi_debug_io(unsigned i) {return 0;}
        double tizi_debug_read(unsigned i) {return 0;}
        void tizi_debug_write(unsigned i,double value) {}
        static char buffer[1024];
        char *tizi_debug_buffer(void){return buffer;}
        const char *tizi_debug_read_text(unsigned i){return "0";}
        int tizi_debug_write_text(unsigned i,unsigned force){return 1;}
        void tizi_debug_release(unsigned i){}
    """)
    exports=['plc_init','plc_run']+['tizi_debug_'+n for n in ['count','interval','name','type','io','read','write','buffer','read_text','write_text','release']]
    wasm=output/'debug-trap.wasm'
    run([SDK/'bin/clang',source,'-O2','-nostdlib','-Wl,--no-entry',*['-Wl,--export='+n for n in exports],'-o',wasm],'debug-trap-build.log')
    payload=wasm.read_bytes();image=output/'debug-trap.bin';image.write_bytes(struct.pack('<II',0x57415300,len(payload))+payload)
    commands=''.join(json.dumps({'cmd':c})+'\n' for c in ['hello','step','status','reset','hello','quit'])
    p=subprocess.run([str(host),str(image)],input=commands,capture_output=True,text=True,timeout=10)
    (output/'smartsim-trap.log').write_text(p.stdout+p.stderr)
    replies=[json.loads(line) for line in p.stdout.splitlines() if line.startswith('{')]
    assert p.returncode==0 and len(replies)==6, p.stdout
    assert replies[0]['backend']=='XCODE/WASM' and replies[0]['ok']
    assert not replies[1]['ok'] and replies[1]['fatal']
    assert not replies[2]['ok'] and replies[2]['fatal']
    assert replies[3]['ok'] and replies[4]['backend']=='XCODE/WASM' and replies[5]['closed']
    results['SmartSim']={'backends':['NCC','XCODE/WASM'],'languages':['ST','LD','FBD','SFC'],'debug_and_failure_recovery':'PASS'}
    small=output/'small_heap_test'
    run(common+['-DXCODE_HEAP_SIZE=8192','-o',small],'small-heap-build.log')
    run([small,output/'ST/plc_program.xcode.bin','reject'],'small-heap-runtime.log')
    (output/'results.json').write_text(json.dumps(results,indent=2))
    print(json.dumps(results,indent=2));print('PASS XCODE editor build, production engine, SmartSim NCC/WASM debugging and failure recovery')
    return 0

if __name__=='__main__':
    try: sys.exit(main())
    except (RuntimeError,subprocess.SubprocessError,AssertionError) as error:
        print('FAIL XCODE:',error,file=sys.stderr);sys.exit(1)
