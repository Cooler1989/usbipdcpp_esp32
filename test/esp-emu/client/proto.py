#!/usr/bin/env python3
"""Raw USB/IP protocol tests (no kernel driver) for the simulated device in ../emu_test."""
import usbip_client
from usbip_client import *
v,c,st,l=devlist()
@T('OP_REQ_DEVLIST fields')
def _():
    eq((v,c,st),(0x111,5,0)); eq(l[0][1:5],(3,0x1209,1,3)); eq(l[0][5],[(8,6,0x50),(255,0,0),(255,1,0)]); return f'busid={l[0][0].decode()}'
@T('import of unknown busid rejected')
def _(): d=Dev(b'9-9'); assert d.st!=0; return f'status={d.st}'
@T('second import of busy device rejected')
def _():
    a=opened(); b=Dev(l[0][0]); assert b.st!=0; r=b.st; a.close(); b.close(); return f'status={r}'
@T('garbage opcode does not kill server')
def _():
    s=conn(); s.sendall(os.urandom(64)); 
    try: s.recv(64)
    except OSError: pass
    s.close(); assert devlist()[3]
@T('descriptors over ep0; actual_length excludes setup')
def _():
    d=opened(); r=d.ctrl(0x80,6,0x100,0,18); eq((r['st'],r['al']),(0,18)); eq(r['data'][8:12],b'\x09\x12\x01\x00'); r=d.ctrl(0x80,6,0x200,0,255); eq(r['al'],87); d.close()
@T('control OUT/IN with data, 0..4096 bytes')
def _():
    d=opened()
    for n in (1,7,64,65,1000,4096):
        p=os.urandom(n); r=d.ctrl(0x40,1,0,0,n,p); eq((r['st'],r['al']),(0,n),f'out {n}'); r=d.ctrl(0xc0,1,0,0,n); eq((r['st'],r['data']),(0,p),f'in {n}')
    d.close()
@T('ep0 STALL -> EPIPE, ep0 usable after')
def _(): d=opened(); eq(d.ctrl(0xc0,0x77,0,0,4)['st'],-32); eq(d.ctrl(0x80,6,0x100,0,18)['st'],0); d.close()
@T('wLength > buffer rejected with EPIPE')
def _(): d=opened(); d.submit(0,1,8,b'',struct.pack('<BBHHH',0x80,6,0x100,0,18)); eq(d.reply()['st'],-32); d.close()
@T('bulk loopback sizes incl. 0, MPS edges, 64K, 130560')
def _():
    d=opened()
    for n in (1,511,512,513,4096,16384,65536,130560):
        p=os.urandom(n); d.submit(4,0,n,p); r=d.reply(); eq((r['st'],r['al']),(0,n),f'out {n}'); d.submit(3,1,n); r=d.reply(); eq((r['st'],r['al']),(0,n),f'in {n}'); eq(r['data'],p,f'data {n}')
    d.submit(4,0,0); eq(d.reply()['st'],0,'zlp out'); d.submit(3,1,512); r=d.reply(); eq((r['st'],r['al']),(0,0),'zlp in'); d.close()
@T('oversize bulk (131072, 200000) rejected, session survives')
def _():
    d=opened()
    for n in (131072,200000): d.submit(3,1,n); eq(d.reply()['st'],-32,str(n))
    eq(d.ctrl(0x80,6,0x100,0,18)['st'],0); d.close()
@T('32 queued bulk OUT + 32 queued IN stay ordered')
def _():
    d=opened(); ps=[bytes([i])*(700+i) for i in range(32)]
    for p in ps: d.submit(4,0,len(p),p)
    for i in range(32): eq(d.reply()['st'],0)
    q=[d.submit(3,1,1024) for _ in ps]
    for i,p in enumerate(ps): r=d.reply(); eq((r['q'],r['data']),(q[i],p),f'#{i}')
    d.close()
@T('interrupt IN stream, 100 reports in sequence')
def _():
    d=opened(); d.ctrl(0x40,2,1,0,0); 
    for _ in range(4): d.submit(5,1,64,interval=7)
    t=time.time()
    for i in range(100): r=d.reply(); eq((r['st'],r['al'],struct.unpack('<I',r['data'][:4])[0]),(0,8,i)); d.submit(5,1,64,interval=7)
    dt=time.time()-t; d.close(); return f'{dt*10:.1f} ms/report (device 8 ms)'
@T('UNLINK pending bulk IN -> RET_UNLINK ECONNRESET')
def _():
    d=opened(); q=d.submit(3,1,512); time.sleep(.1); u=d.unlink(q); r=d.reply(); eq((r['c'],r['q'],r['st']),(4,u,-104)); d.close()
@T('UNLINK one of 8 pending: other 7 survive, in order')
def _():
    d=opened(); qs=[d.submit(3,1,512) for _ in range(8)]; time.sleep(.1); u=d.unlink(qs[3]); r=d.reply(); eq((r['c'],r['q'],r['st']),(4,u,-104)); time.sleep(.2)
    for i in range(7): d.submit(4,0,10,bytes([i])*10)
    got=[]; 
    for _ in range(14):
        r=d.reply()
        if r['q'] in qs: got.append((r['q'],r['data'][:1]))
    want=[q for q in qs if q!=qs[3]]; eq([g[0] for g in got],want,'order'); eq([g[1][0] for g in got],list(range(7)),'data'); d.close()
@T('UNLINK of completed seqnum -> status 0')
def _(): d=opened(); r=d.ctrl(0x80,6,0x100,0,18); u=d.unlink(r['q']); r=d.reply(); eq((r['c'],r['q'],r['st']),(4,u,0)); d.close()
@T('bulk STALL -> EPIPE, CLEAR_FEATURE recovers')
def _():
    d=opened(); d.ctrl(0x40,3,0,0x83,0); d.submit(3,1,512); eq(d.reply()['st'],-32); eq(d.ctrl(0x02,1,0,0x83,0)['st'],0,'clear'); d.submit(4,0,5,b'hello'); d.reply(); d.submit(3,1,512); r=d.reply(); eq((r['st'],r['data']),(0,b'hello')); d.close()
def odd(d):
    st=lambda: struct.unpack('<8I',d.ctrl(0xc0,5,0,0,32)['data'])
    for _ in range(3):
        if st()[6]&3==3: return st()[7]
        d.submit(4,0,5,b'parit'); d.reply(); d.submit(3,1,512); d.reply()
    raise AssertionError('parity %x'%st()[6])
def loop_ok(d):
    lost=0
    for i in range(3):
        d.submit(4,0,6,b'msg%03d'%i); d.reply()
    got=[]; d.s.settimeout(1.5)
    for i in range(3): d.submit(3,1,512)
    try:
        for i in range(3): got.append(d.reply()['data'])
    except TimeoutError: pass
    d.close(); eq(got,[b'msg%03d'%i for i in range(3)],'data after toggle reset')
@T('TOGGLE: CLEAR_FEATURE(HALT) IN+OUT at odd parity loses no data')
def _():
    d=opened(); odd(d); d.ctrl(0x40,3,0,0x83,0); d.ctrl(0x40,3,0,0x04,0); d.submit(3,1,512); eq(d.reply()['st'],-32); d.submit(4,0,1,b'x'); eq(d.reply()['st'],-32)
    eq(d.ctrl(2,1,0,0x83,0)['st'],0); eq(d.ctrl(2,1,0,0x04,0)['st'],0); loop_ok(d)
@T('TOGGLE: SET_CONFIGURATION at odd parity (every re-attach) loses no data')
def _(): d=opened(); odd(d); eq(d.ctrl(0,9,1,0,0)['st'],0); loop_ok(d)
@T('SET_INTERFACE alt1 + 40 ISO URBs x 8 pkts, then alt0')
def _():
    d=opened(); eq(d.ctrl(0x01,11,1,2,0)['st'],0,'alt1'); eq(d.ctrl(0x81,10,0,2,1)['data'],b'\1','get'); 
    def sub(): d.submit(6,1,4096,iso=[512]*8,interval=1)
    for _ in range(4): sub()
    n=0; nxt=None
    for k in range(40):
        r=d.reply(); eq((r['st'],len(r['iso']),r['ec']),(0,8,0)); eq(sum(x[2] for x in r['iso']),r['al'],'sum'); o=0
        for off,ln,al,stt in r['iso']:
            eq(stt,0); c=struct.unpack('<I',r['data'][o:o+4])[0]; 
            if nxt is not None: eq(c,nxt,'iso seq')
            nxt=c+1; o+=al; n+=1
        if k<36: sub()
    eq(d.ctrl(0x01,11,0,2,0)['st'],0,'alt0'); d.close(); return f'{n} packets'
@T('SET_INTERFACE bad alt rejected')
def _(): d=opened(); eq(d.ctrl(0x01,11,5,2,0)['st'],-32); d.close()
@T('disconnect left in alt1: next session starts at alt0')
def _(): d=opened(); d.ctrl(0x01,11,1,2,0); d.close(); time.sleep(.3); d=opened(); eq(d.ctrl(0x81,10,0,2,1)['data'],b'\0'); d.close()
@T('abrupt close with 20 URBs in flight, then reconnect x10')
def _():
    for _ in range(10):
        d=opened(); [d.submit(3,1,4096) for _ in range(20)]; d.s.setsockopt(1,13,struct.pack('ii',1,0)); d.close()
    d=opened(); eq(d.ctrl(0x80,6,0x100,0,18)['st'],0); d.close()
@T('duplicate in-flight seqnum rejected')
def _():
    d=opened(); d.submit(3,1,512,seq=500); d.submit(3,1,512,seq=500); eq(d.reply()['st'],-32); d.close()
@T('short IN without SHORT_NOT_OK -> 0')
def _(): d=opened(); d.submit(4,0,5,b'hello'); d.reply(); d.submit(3,1,512); r=d.reply(); d.close(); eq((r['st'],r['data']),(0,b'hello'))
@T('short IN with URB_SHORT_NOT_OK -> -EREMOTEIO(-121) as Linux HCDs report')
def _(): d=opened(); d.submit(4,0,5,b'hello'); d.reply(); d.submit(3,1,512,flags=1); r=d.reply(); d.close(); eq((r['st'],r['data']),(-121,b'hello'))
@T('CLEAR_FEATURE(HALT) on a non-halted endpoint succeeds')
def _(): d=opened(); r=d.ctrl(2,1,0,0x83,0); d.close(); eq(r['st'],0)
@T('hot-unplug mid-transfer: session ends, device delisted, relisted on replug')
def _():
    d=opened(); [d.submit(3,1,512) for _ in range(5)]; d.ctrl(0x40,4,200,2000,0); t=time.time(); n=0
    try:
        while 1: d.reply(); n+=1
    except (EOFError,ConnectionError): pass
    end=time.time()-t; time.sleep(.3); eq(len(devlist()[3]),0,'delisted'); 
    while not devlist()[3]:
        assert time.time()-t<12,'never relisted'; time.sleep(.2)
    usbip_client.BUS=None; d=opened(); eq(d.ctrl(0x80,6,0x100,0,18)['st'],0); d.close(); return f'closed after {end:.2f}s, {n} final replies'
print(f'== {sum(res)}/{len(res)} passed'); sys.exit(sum(res)!=len(res))
