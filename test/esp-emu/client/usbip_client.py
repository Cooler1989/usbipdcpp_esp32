#!/usr/bin/env python3
"""Minimal raw USB/IP client. Server: 127.0.0.1:$PORT (default 3240)."""
import socket, struct, sys, time, os
H=('127.0.0.1',int(os.environ.get('PORT','3240'))); BUS=None  # looked up on first use
res=[]
def rx(s,n):
    b=b''
    while len(b)<n:
        c=s.recv(n-len(b))
        if not c: raise EOFError(f'closed after {len(b)}/{n}')
        b+=c
    return b
def conn(t=6): s=socket.create_connection(H,t); s.settimeout(t); s.setsockopt(6,1,1); return s
def devlist():
    s=conn(); s.sendall(struct.pack('>HHI',0x111,0x8005,0)); v,c,st,n=struct.unpack('>HHII',rx(s,12)); out=[]
    for _ in range(n):
        d=rx(s,312); bus=d[256:288].rstrip(b'\0'); bn,dn,sp,vid,pid,bcd=struct.unpack('>IIIHHH',d[288:306]); ni=d[311]
        out.append((bus,sp,vid,pid,ni,[tuple(rx(s,4)[:3]) for _ in range(ni)]))
    s.close(); return v,c,st,out
class Dev:
    def __init__(s,bus):
        s.s=conn(); s.s.sendall(struct.pack('>HHI32s',0x111,0x8003,0,bus)); s.st=struct.unpack('>HHI',rx(s.s,8))[2]
        if s.st==0: s.info=rx(s.s,312)
        s.q=0
    def submit(s,ep,d,ln,data=b'',setup=b'\0'*8,flags=0,iso=None,interval=0,seq=None):
        s.q+=1; q=seq or s.q
        m=struct.pack('>IIIIIIiiii8s',1,q,0x10001,d,ep,flags,ln,0,len(iso) if iso else -1,interval,setup)+data
        if iso:
            o=0
            for l in iso: m+=struct.pack('>IIII',o,l,0,0); o+=l
        s.s.sendall(m); s.dirs=getattr(s,'dirs',{}); s.dirs[q]=d; return q
    def unlink(s,t): s.q+=1; s.s.sendall(struct.pack('>IIIIII24x',2,s.q,0x10001,0,0,t)); return s.q
    def reply(s):
        h=rx(s.s,48); c,q,_,_,_,st,al,sf,np,ec=struct.unpack('>IIIIIiiiii',h[:40]); data=b''; iso=[]
        if c==3:
            if s.dirs.get(q) and al>0: data=rx(s.s,al)
            if np>0: iso=[struct.unpack('>IIIi',rx(s.s,16)) for _ in range(np)]
        return dict(c=c,q=q,st=st,al=al,data=data,iso=iso,ec=ec)
    def ctrl(s,rt,rq,v,i,ln,data=b''):
        s.submit(0,rt>>7,ln,data,struct.pack('<BBHHH',rt,rq,v,i,ln)); return s.reply()
    def close(s): s.s.close()
def T(name):
    def w(f):
        t=time.time()
        try: r=f(); ok=True
        except Exception as e: r=f'{type(e).__name__}: {e}'; ok=False
        res.append(ok); print(f"{'PASS' if ok else 'FAIL'}  {name}  [{time.time()-t:.2f}s] {r or ''}",flush=True)
    return w
def eq(a,b,m=''): assert a==b,f'{m} got {a!r} want {b!r}'
def opened():
    global BUS
    if BUS is None: BUS=devlist()[3][0][0]
    for _ in range(40):
        d=Dev(BUS)
        if d.st==0: return d
        d.close(); time.sleep(.1)
    raise AssertionError(f'import status {d.st}')
def wait_ready(seconds):
    """Wait until the server answers and lists a device (Ethernet is up before the server is)."""
    end=time.time()+seconds
    while time.time()<end:
        try:
            if devlist()[3]: return True
        except (OSError,EOFError): pass
        time.sleep(.3)
    return False
if __name__=='__main__': sys.exit(not wait_ready(60))
