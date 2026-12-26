#!/usr/bin/env python3
"""Free-heap change per connection. Usage: leak.py <emulator-output>  (work/<tag>.out of emu.sh)"""
import re
from usbip_client import *
def heap():
    rd=lambda: open(sys.argv[1]).read(); n=rd().count('Free:')
    while rd().count('Free:')<n+2: time.sleep(.2)
    return int(re.findall(r'Free: (\d+), Min',rd())[-1])
def imp(): d=opened(); d.close()
opened().close(); h=heap()
for name,f,n in (('devlist',devlist,30),('import only',imp,30),('devlist again',devlist,30)):
    for _ in range(n): f()
    g=heap(); print(f'{name}: {(h-g)/n:.0f} bytes/connection',flush=True); h=g
