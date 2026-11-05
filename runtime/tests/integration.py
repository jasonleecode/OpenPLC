#!/usr/bin/env python3
"""Exercise the production Linux runtime over real TCP and a pseudo-terminal UART.
No hardware emulation claims: IAP, GPIO, electrical UART and board timing need hardware tests.
"""
import argparse, contextlib, json, os, pathlib, select, socket, struct, subprocess, tempfile, time, tty, zlib
ROOT = pathlib.Path(__file__).resolve().parents[2]
def frame(cmd, seq, session, data=b''):
    raw=struct.pack('<BBBBIIH',2,0,cmd,0,seq,session,len(data))+data
    raw+=struct.pack('<I',zlib.crc32(raw))
    return b'~'+raw.replace(b'}',b'}]').replace(b'~',b'}^')+b'~'
class Client:
    def __init__(self, fd): self.fd=fd;self.seq=1;self.session=0;self.buf=bytearray();self.escape=False;self.active=False
    def write(self,b):
        if isinstance(self.fd,int):
            while b: b=b[os.write(self.fd,b):]
        else:self.fd.sendall(b)
    def read(self,timeout=4):
        end=time.monotonic()+timeout
        while time.monotonic()<end:
            ready,_,_=select.select([self.fd],[],[],max(0,end-time.monotonic()))
            if not ready: break
            b=os.read(self.fd,1) if isinstance(self.fd,int) else self.fd.recv(1)
            if not b: raise EOFError('runtime disconnected')
            b=b[0]
            if b==126:
                raw=bytes(self.buf);self.buf.clear();self.active=True;self.escape=False
                if len(raw)>=18 and zlib.crc32(raw[:-4])==struct.unpack('<I',raw[-4:])[0]:
                    version,flags,cmd,status,seq,session,n=struct.unpack('<BBBBIIH',raw[:14]);assert version==2 and flags==1 and n==len(raw)-18
                    return cmd,status,seq,session,raw[14:-4]
            elif self.active:
                if self.escape:self.buf.append(b^32);self.escape=False
                elif b==125:self.escape=True
                else:self.buf.append(b)
        raise TimeoutError('runtime response timeout')
    def call(self,cmd,data=b'',status=0):
        self.last=frame(cmd,self.seq,self.session,data);self.write(self.last);reply=self.read()
        assert reply[:3]==(cmd,status,self.seq),reply
        self.seq+=1
        if cmd==0x30 and status==0:self.session=reply[3]
        return reply[4]
    def hello(self):return self.call(0x30)
    def close(self):
        if self.session:self.call(0x31);self.session=0
        if not isinstance(self.fd,int):self.fd.close()
    def download(self,image,mode,wrong_crc=False):
        crc=zlib.crc32(image)^(1 if wrong_crc else 0)
        self.call(0x40,struct.pack('<BII',mode,len(image),crc))
        for off in range(0,len(image),256):self.call(0x41,struct.pack('<I',off)+image[off:off+256])
        self.call(0x42,status=8 if wrong_crc else 0)
    def status(self):return self.call(0x10)
    def read_value(self,index):return self.call(0x21,struct.pack('<H',index))
    def symbols(self):
        meta=self.call(0x20);count=struct.unpack('<H',meta[2:4])[0];result={}
        for i in range(count):
            d=self.call(0x26,struct.pack('<H',i));result[d[3:].decode()]=(i,d[0],struct.unpack('<H',d[1:3])[0])
        return result
@contextlib.contextmanager
def server(binary,store,serial=None,image=None,mode=None,token=""):
    args=[str(binary),'--port','0','--store',str(store),'--inputs','1']
    if serial:args+=['--serial',serial]
    if image:args+=['--image',str(image),'--mode',mode]
    p=subprocess.Popen(args,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True,env=dict(os.environ,TIZI_ACCESS_TOKEN=token))
    try:
        ready,_,_=select.select([p.stdout],[],[],6);assert ready,'runtime did not start'
        line=p.stdout.readline();assert 'listening' in line,(line,p.stderr.read() if p.poll() is not None else '')
        port=int(line.split('listening ')[1].split()[0].split(':')[1]);yield p,port
    finally:
        p.terminate()
        try:p.wait(timeout=4)
        except subprocess.TimeoutExpired:p.kill();p.wait()
        assert p.returncode==0, p.stderr.read()
def tcp(port):return Client(socket.create_connection(('127.0.0.1',port),timeout=3))
def check_program(c):
    syms=c.symbols();count=next(v[0] for k,v in syms.items() if k.endswith('.COUNT'));msg=next(v[0] for k,v in syms.items() if k.endswith('.MESSAGE'))
    c.call(0x25,b'\0');c.call(0x25,b'\1');assert struct.unpack('<i',c.read_value(count)[1:])[0]==1
    c.call(0x25,b'\1');retry=c.last;c.write(retry);assert c.read()[1]==0
    assert struct.unpack('<i',c.read_value(count)[1:])[0]==2 # repeated step executes exactly once
    c.call(0x23,struct.pack('<Hi',count,41));c.call(0x25,b'\1');assert c.read_value(count)==b'\1'+struct.pack('<i',41)
    c.call(0x24,struct.pack('<H',count));c.call(0x25,b'\1');assert c.read_value(count)[0]==0
    text=b'~}serial';size=next(v[2] for k,v in syms.items() if k.endswith('.MESSAGE'));c.call(0x22,struct.pack('<H',msg)+bytes([len(text)])+text+bytes(size-1-len(text)));assert c.read_value(msg)[2:2+len(text)]==text
    c.call(0x25,b'\0');c.call(0x27,struct.pack('<HBi',count,3,3));c.call(0x11,b'\1')
    deadline=time.monotonic()+2
    while c.status()[0]!=2:
        assert time.monotonic()<deadline;time.sleep(.01)
    assert struct.unpack('<i',c.read_value(count)[1:])[0]==3
    c.call(0x27,b'\xff\xff');c.call(0x11,b'\1');time.sleep(.04)
    indexes=[v[0] for v in syms.values()];info=c.call(0x32,b''.join(struct.pack('<H',i) for i in indexes));length,tick,ns=struct.unpack('<IQQ',info)
    time.sleep(.04);data=b''
    while len(data)<length:data+=c.call(0x33,struct.pack('<I',len(data)))
    assert struct.unpack('<H',data[:2])[0]==len(indexes)
    assert struct.unpack('<Q',c.status()[5:13])[0]>tick
    c.call(0x11,b'\2');s=c.status();time.sleep(.03);assert c.status()[5:21]==s[5:21]
    c.call(0x11,b'\0');assert c.call(0x12)[1]==0
    c.call(0x25,b'\0');c.call(0x25,b'\1');assert c.call(0x12)[1]==0;c.call(0x25,b'\1');assert c.call(0x12)[1]==1
    return count

def run(binary,artifacts):
    with tempfile.TemporaryDirectory(prefix='tizi-runtime-test-') as temporary:
        root=pathlib.Path(temporary)
        with server(binary,root/'auth',token='right~}') as (_,port):
            c=tcp(port);c.call(0x30,b'wrong',status=6);c.call(0x30,b'right~}');assert c.session;c.close()
        ncc_binary=ROOT/'runtime/build-host-ncc/tizi-runtime'
        if ncc_binary.exists():
            with server(ncc_binary,root/'ncc-only') as (_,port):
                c=tcp(port);hello=c.hello();assert hello[0]==1;c.call(0x40,struct.pack('<BII',2,16,0),status=2);c.close()
        for name,mode in [('NCC',1),('XCODE',2)]:
            image=pathlib.Path(artifacts[name]).read_bytes();store=root/name
            master,slave=os.openpty();tty.setraw(master);slave_name=os.ttyname(slave)
            with server(binary,store,slave_name) as (p,port):
                c=tcp(port);c.hello();c.call(0x20,status=3)
                competitor=tcp(port);competitor.call(0x30,status=4);competitor.fd.close()
                # A corrupt header and timed-out partial frame must not consume a transaction.
                bad=bytearray(frame(1,c.seq,c.session));bad[3]^=1;c.write(bytes(bad));c.write(frame(1,c.seq,c.session)[:6]);time.sleep(.3)
                wire=frame(1,c.seq,c.session)
                for part in [wire[:3],wire[3:8],wire[8:]]:c.write(part)
                assert c.read()[:3]==(1,0,c.seq);c.seq+=1
                c.download(image,mode);index=check_program(c)
                previous=(store/'program.bin').read_bytes();c.download(image,mode,True);c.call(0x43);assert (store/'program.bin').read_bytes()==previous
                # A valid transfer CRC with an invalid executable must preserve the previous image.
                broken=b'not executable';c.call(0x40,struct.pack('<BII',mode,len(broken),zlib.crc32(broken)));c.call(0x41,struct.pack('<I',0)+broken);c.call(0x42,status=8);assert (store/'program.bin').read_bytes()==previous
                c.call(0x23,struct.pack('<Hi',index,777));c.close()
                serial=Client(master);serial.hello();assert serial.read_value(index)[0]==0;check_program(serial)
                serial.call(0x23,struct.pack('<Hi',index,888));time.sleep(5.2) # lost UART client: lease must clear forces
                serial.call(0x10,status=5);serial.session=0;serial.hello();assert serial.read_value(index)[0]==0
                # The same executable is downloadable over serial too, including escaped binary bytes.
                serial.download(image,mode);check_program(serial);serial.close()
                # Disconnect halfway through download: no partially installed image.
                c=tcp(port);c.hello();c.call(0x40,struct.pack('<BII',mode,len(image),zlib.crc32(image)));c.call(0x41,struct.pack('<I',0)+image[:256]);c.fd.close();time.sleep(.03)
                assert (store/'program.bin').read_bytes()==previous
            os.close(master);os.close(slave)
            with server(binary,store) as (_,port):
                c=tcp(port);c.hello();assert c.status()[0]==0;check_program(c);c.close()
            print(f'{name}: real TCP + PTY serial, download/persistence, debug/I/O, replay, CRC, lease and snapshot tests passed',flush=True)
        # Fault and hang supervision uses actual native modules, not transport mocks.
        source=root/'bad.c';base='''#include "tizi_abi.h"
static void setup(const SystemAPI_t*a){(void)a;}
static void loop(void){ BODY }
static int debug(uint8_t op,uint16_t i,uint8_t*b,uint16_t*n){(void)i;if(op==0x20){for(int j=0;j<36;j++)b[j]=0;b[0]=1;b[1]=3;*n=36;return 1;}return 0;}
unsigned tizi_period_ms(void){return 10;}
const UserLogic_t tizi_user_api={USER_LOGIC_MAGIC,2,setup,loop,4,4,10,debug};
'''
        for case,body in [('hang','for(;;){}'),('crash','*(volatile int*)0=1;')]:
            source.write_text(base.replace('BODY',body));module=root/(case+'.so');subprocess.run(['cc','-shared','-fPIC','-I',str(ROOT/'runtime/include'),str(source),'-o',str(module)],check=True)
            with server(binary,root/case,image=module,mode='NCC') as (_,port):
                c=tcp(port);c.hello();c.call(0x25,b'\1',status=9);assert c.status()[0]==3
                c.call(0x25,b'\0');assert c.status()[0]==0
                c.download(pathlib.Path(artifacts['NCC']).read_bytes(),1);check_program(c);c.close()
            print(f'{case}: worker fault isolated; reset and replacement recover',flush=True)
        for case,body in [('wasm-hang','for(;;){}'),('wasm-trap','__builtin_trap();')]:
            source.write_text("static unsigned char buffer[264]; void plc_init(void){} unsigned plc_period_ms(void){return 10;} void plc_run(unsigned ms){(void)ms;"+body+"} unsigned plc_debug_buffer(void){return (unsigned)buffer;} int plc_debug_request(unsigned op,unsigned index,unsigned n){(void)index;(void)n;if(op!=32)return -1;for(int i=0;i<36;i++)buffer[i]=0;buffer[0]=1;buffer[1]=3;return 36;}")
            wasm=root/(case+'.wasm');sdk=ROOT/'editor/tools/wasm/wasi-sdk/bin/clang'
            exports=['plc_init','plc_run','plc_period_ms','plc_debug_buffer','plc_debug_request']
            subprocess.run([str(sdk),'-O0','-nostdlib','-Wl,--no-entry',*[f'-Wl,--export={e}' for e in exports],str(source),'-o',str(wasm)],check=True)
            data=wasm.read_bytes();image=root/(case+'.bin');image.write_bytes(struct.pack('<II',0x57415300,len(data))+data)
            with server(binary,root/case,image=image,mode='XCODE') as (_,port):
                c=tcp(port);c.hello();c.call(0x25,b'\1',status=9);assert c.status()[0]==3
                c.call(0x25,b'\0');assert c.status()[0]==0;c.download(pathlib.Path(artifacts['XCODE']).read_bytes(),2);check_program(c);c.close()
            print(f'{case}: WAMR fault isolated; reset and replacement recover',flush=True)

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--runtime',type=pathlib.Path,default=ROOT/'runtime/build-host/tizi-runtime');parser.add_argument('--artifacts',type=pathlib.Path,required=True);a=parser.parse_args()
    run(a.runtime,json.loads(a.artifacts.read_text()))
