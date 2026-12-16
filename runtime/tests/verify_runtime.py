#!/usr/bin/env python3
"""Manual, reproducible runtime + editor integration; deliberately not a CI workflow."""
import argparse, json, os, pathlib, subprocess, tempfile
ROOT=pathlib.Path(__file__).resolve().parents[2]
def main():
    p=argparse.ArgumentParser();p.add_argument('--editor-build',type=pathlib.Path,default=ROOT/'editor/build');p.add_argument('--runtime-build',type=pathlib.Path,default=ROOT/'runtime/build-host');p.add_argument('--output',type=pathlib.Path);a=p.parse_args()
    output=a.output or pathlib.Path(tempfile.mkdtemp(prefix='tizi-runtime-verification-'));output.mkdir(parents=True,exist_ok=True)
    print('Artifacts:',output,flush=True)
    def run(args,env=None):subprocess.run([str(x) for x in args],check=True,cwd=ROOT,env=env)
    run(['cmake','-S',ROOT/'runtime','-B',a.runtime_build]);run(['cmake','--build',a.runtime_build,'-j4'])
    run(['ctest','--test-dir',a.runtime_build,'--output-on-failure'])
    env=dict(os.environ,QT_QPA_PLATFORM='offscreen',TIZI_RUNTIME_OUTPUT=str(output))
    run([a.editor_build/'TiZiPersistenceTests','runtimeBuild'],env)
    run(['python3',ROOT/'runtime/tests/integration.py','--runtime',a.runtime_build/'tizi-runtime','--artifacts',output/'artifacts.json'])
    images=json.loads((output/'artifacts.json').read_text());env.update(TIZI_RUNTIME_BIN=str(a.runtime_build/'tizi-runtime'),TIZI_RUNTIME_NCC=images['NCC'],TIZI_RUNTIME_XCODE=images['XCODE'])
    if 'TIZI_ENABLE_UCODE:BOOL=ON' in (a.runtime_build/'CMakeCache.txt').read_text().splitlines():
        run([a.editor_build/'TiZiPersistenceTests','ucodeBuild','ucodeBlocks','ucodeBistable','ucodeFunctions','ucodeReal','ucodeMath','ucodeBits','ucodeShifts','ucodeMod','ucodeIntegers','ucodeProjects','ucodeLargeProject','ucodeCompound','ucodeValues','ucodeLoops','ucodeFirmware','ucodeRetain','ucodeMux','smartSimMappings','smartSimDeviceWords','deployment'],env)
        run(['python3',ROOT/'runtime/tests/compare_projects.py',output])
        env['TIZI_RUNTIME_UCODE']=str(output/'st.tzr')
        run([a.editor_build/'TiZiProtocolTests','productionRuntime:UCODE','ucodeSession'],env)
        env['TIZI_RUNTIME_UCODE']=str(output/'ld.tzr')
    run([a.editor_build/'TiZiProtocolTests','productionRuntime'],env)
    print('PASS: production runtime and editor integration; physical boards remain pending',flush=True)
if __name__=='__main__':main()
