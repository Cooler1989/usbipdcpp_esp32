#!/bin/bash
# Real vhci_hcd test, run in privileged container. Only touches the disk it attached (checked by model+size).
R=0; say(){ echo "$1  $2"; [ "$1" = FAIL ] && R=1; return 0; }
PORT=${PORT:-3240}; U="usbip --tcp-port $PORT"
B=$($U list -r 127.0.0.1 | tee /dev/stderr | grep -oE '^ +[0-9.-]+:' | tr -d ' :' | head -1); [ -n "$B" ] && say PASS "usbip list: $B" || { say FAIL list; exit 1; }
finddisk(){ for _k in $(seq 60); do for d in /sys/block/sd*; do [ "$(cat $d/device/model 2>/dev/null | xargs)" = RAMDISK ] && [ "$(cat $d/size)" = 2048 ] && { D=/dev/$(basename $d); return 0; }; done; sleep .1; done; return 1; }
port(){ usbip port 2>/dev/null | grep -B1 '1209:0001' | grep -oE '^Port [0-9]+' | grep -oE '[0-9]+' | head -1; }
$U attach -r 127.0.0.1 -b $B && say PASS attach || say FAIL attach
sleep 1; lsusb -d 1209:0001 && say PASS "enumerated by host kernel" || say FAIL enumerate
if finddisk; then say PASS "usb-storage disk $D"
 [ -b $D ] || mknod $D b $(cat /sys/block/$(basename $D)/dev | tr : ' ')
 dd if=/dev/urandom of=/tmp/r bs=1M count=1 status=none
 dd if=/tmp/r of=$D bs=64k oflag=direct 2>&1 | tail -1; dd if=$D of=/tmp/b bs=64k iflag=direct 2>&1 | tail -1
 cmp /tmp/r /tmp/b && say PASS "1 MiB write/read-back identical" || say FAIL "disk data mismatch"
else say FAIL "no disk"; fi
python3 - <<'P' && say PASS "libusb bulk/iso-iface/stall via usbfs" || say FAIL "libusb"
import usb.core,usb.util,os
d=usb.core.find(idVendor=0x1209,idProduct=1); print('strings:',d.manufacturer,'|',d.product,'|',d.serial_number)
usb.util.claim_interface(d,1)
for n in (1,512,16384,65536): p=os.urandom(n); assert d.write(4,p,3000)==n; assert bytes(d.read(0x83,n if n%512 else n+512,3000))==p,n
try: d.read(0x83,512,200); raise SystemExit('expected timeout')
except usb.core.USBTimeoutError: print('read timeout -> unlink ok')
usb.util.claim_interface(d,2); d.set_interface_altsetting(2,1); d.set_interface_altsetting(2,0); print('altsetting ok')
P
for i in 1 2 3 4 5 6; do
 P=$(port); usbip detach -p $P >/dev/null 2>&1; sleep .7; $U attach -r 127.0.0.1 -b $B || say FAIL "re-attach $i"
 s=$(date +%s%N); if finddisk && [ -b $D -o ! -e $D ]; then [ -b $D ] || mknod $D b $(cat /sys/block/$(basename $D)/dev | tr : ' '); timeout 20 dd if=$D bs=64k iflag=direct status=none 2>/dev/null | cmp - /tmp/r >/dev/null && say PASS "re-attach $i data ok $(( ($(date +%s%N)-s)/1000000 )) ms" || say FAIL "re-attach $i read"; else say FAIL "re-attach $i: no disk within 6s"; fi
done
P=$(port); [ -n "$P" ] && usbip detach -p $P && say PASS detach; exit $R
