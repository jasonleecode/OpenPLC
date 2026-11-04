#!/usr/bin/env python3
# Diagnostic reproductions, deliberately separate from the passing regression suite.
from pathlib import Path
import argparse, subprocess, xml.etree.ElementTree as ET, json
parser = argparse.ArgumentParser(description="Manual graph-to-ST audit; exits nonzero for reproduced defects.")
parser.add_argument('--stgen', type=Path, default=Path('/tmp/tizi-build-pipeline-test/stgen_cli'))
parser.add_argument('--output', type=Path, default=Path('/tmp/openplc-graph-review'))
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
work = args.output.resolve()
work.mkdir(parents=True, exist_ok=True)
stgen = args.stgen.resolve()
matiec=root/'editor/tools/matiec_linux'
def inp(lid, expr): return f'<inVariable localId="{lid}"><expression>{expr}</expression><connectionPointOut/></inVariable>'
def block(lid, typ, args, outputs=('OUT',)):
    ports=''.join(f'<variable formalParameter="{port}"><connectionPointIn><connection refLocalId="{src}" formalParameter="{param}"/></connectionPointIn></variable>' for port,src,param in args)
    outs=''.join(f'<variable formalParameter="{p}"><connectionPointOut/></variable>' for p in outputs)
    return f'<block localId="{lid}" typeName="{typ}"><inputVariables>{ports}</inputVariables><outputVariables>{outs}</outputVariables></block>'
def out(lid, name, src, param='OUT'):
    return f'<outVariable localId="{lid}"><expression>{name}</expression><connectionPointIn><connection refLocalId="{src}" formalParameter="{param}"/></connectionPointIn></outVariable>'
def coil(lid, name, src):
    return f'<coil localId="{lid}"><variable>{name}</variable><connectionPointIn><connection refLocalId="{src}"/></connectionPointIn><connectionPointOut/></coil>'
cases=[
('duplicate_dependency',inp(1,'A')+block(40,'NOT',[('IN',1,'')])+block(50,'AND',[('IN1',40,'OUT'),('IN2',40,'OUT')])+out(2,'Y',50), [('A','BOOL','FALSE'),('Y','BOOL','FALSE')], 'return RESOURCE1__MAIN_INSTANCE.Y.value == 1 ? 0 : 1;'),
('coil_chain',inp(1,'A')+coil(2,'Y',1)+coil(3,'Z',2), [('A','BOOL','TRUE'),('Y','BOOL','FALSE'),('Z','BOOL','FALSE')], 'return RESOURCE1__MAIN_INSTANCE.Y.value && RESOURCE1__MAIN_INSTANCE.Z.value ? 0 : 1;'),
('unknown_port',inp(1,'A')+block(2,'NOT',[('IN',1,'')])+out(3,'Y',2,'MISSING'), [('A','BOOL','FALSE'),('Y','BOOL','FALSE')],None),
('missing_reference',out(1,'Y',999), [('Y','BOOL','FALSE')],None),
('connector',inp(1,'A')+'<connector localId="2" name="bus"><connectionPointIn><connection refLocalId="1"/></connectionPointIn></connector><continuation localId="3" name="bus"><connectionPointOut/></continuation>'+out(4,'Y',3,''), [('A','BOOL','TRUE'),('Y','BOOL','FALSE')], 'return RESOURCE1__MAIN_INSTANCE.Y.value == 1 ? 0 : 1;'),
('shared_function_output',inp(1,'X')+inp(3,'INT#1')+block(2,'ADD',[('IN1',1,''),('IN2',3,'')])+out(4,'X',2)+out(5,'Y',2), [('X','INT','1'),('Y','INT','0')], 'return RESOURCE1__MAIN_INSTANCE.X.value == 2 && RESOURCE1__MAIN_INSTANCE.Y.value == 2 ? 0 : 1;'),
('function_eno_first',inp(1,'INT#2')+inp(2,'INT#3')+block(3,'ADD',[('IN1',1,''),('IN2',2,'')],('ENO','OUT'))+out(4,'Y',3), [('Y','INT','0')], 'return RESOURCE1__MAIN_INSTANCE.Y.value == 5 ? 0 : 1;')
]
results=[]
for name,graph,variables,assertion in cases:
    d=work/name;d.mkdir(exist_ok=True)
    project=ET.Element('TiZiProject');p=ET.SubElement(project,'pou',name='main',type='program',language='FBD');vs=ET.SubElement(p,'variables')
    for n,t,i in variables:ET.SubElement(vs,'var',name=n,type=t,init=i,**{'class':'Local'})
    ET.SubElement(p,'graphical').text='FBD\n<FBD>'+graph+'</FBD>'
    xml=d/'project.tizi';ET.ElementTree(project).write(xml,encoding='utf-8')
    generated=subprocess.run([str(stgen),str(xml)],capture_output=True,text=True)
    st=d/'program.st';st.write_text(generated.stdout)
    rec={'case':name,'generator_exit':generated.returncode,'generator_error':generated.stderr.strip()}
    if generated.returncode==0:
        compile=subprocess.run([str(matiec/'iec2c'),'-p','-i','-I',str(matiec/'lib'),'-T',str(d),str(st)],capture_output=True,text=True)
        rec['matiec_exit']=compile.returncode;rec['matiec_error']=compile.stderr.strip()
        if assertion and compile.returncode==0:
            harness=d/'test.c';harness.write_text('#include "iec_std_lib.h"\n#include "POUS.h"\nTIME __CURRENT_TIME; BOOL __DEBUG=0;\nextern MAIN RESOURCE1__MAIN_INSTANCE;\nextern void config_init__(void);extern void config_run__(unsigned long);\nint main(void){config_init__();config_run__(0);'+assertion+'}\n')
            cc=subprocess.run(['cc','-w','-I',str(matiec/'lib/C'),'-I',str(d),str(harness),str(d/'config.c'),str(d/'resource1.c'),'-lm','-o',str(d/'test')],capture_output=True,text=True)
            rec['cc_exit']=cc.returncode
            if cc.returncode==0: rec['expected_behavior_exit']=subprocess.run([str(d/'test')]).returncode
    rec['passes_expected_behavior'] = (rec.get('expected_behavior_exit') == 0) if assertion else (generated.returncode != 0)
    results.append(rec)
(work/'compiler-results.json').write_text(json.dumps(results,ensure_ascii=False,indent=2))
for r in results: print(json.dumps(r,ensure_ascii=False))

raise SystemExit(0 if all(r['passes_expected_behavior'] for r in results) else 1)
