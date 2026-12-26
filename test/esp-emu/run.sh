#!/bin/bash
# Run the suites, each in its own emulator, in parallel: run.sh [proto] [kernel]   (default: both)
# "kernel" attaches the simulated device to THIS machine with vhci_hcd, from a privileged container.
set -uo pipefail
T=$(cd "$(dirname "$0")" && pwd); W=$T/work; P=${BASE_PORT:-3240}
[ $# -gt 0 ] || set -- proto kernel
pids=(); trap 'kill "${pids[@]}" 2>/dev/null' EXIT
start(){ # tag offset
  "$T/emu.sh" "$1" $((P+$2)) $((18080+$2)) $((5556+$2)) 600 & pids+=($!)
  for _ in $(seq 120); do grep -qs 'ETH got ip' "$W/$1.out" && { sleep 1; return 0; }; kill -0 $! 2>/dev/null || break; sleep .5; done
  echo "FAIL  emulator '$1' did not come up, see $W/$1.out"; return 1
}
proto(){ start proto 0 && PORT=$P timeout 180 python3 "$T/client/proto.py"; }
kernel(){
  [ -d /sys/devices/platform/vhci_hcd.0 ] || { echo "FAIL  vhci_hcd is not loaded: sudo modprobe vhci_hcd"; return 1; }
  docker build -q -t emu-usbip-client "$T/client" >/dev/null && start kernel 1 &&
  docker run --rm --privileged --network host -e PORT=$((P+1)) -v /dev:/dev -v "$T/client:/t:ro" \
    emu-usbip-client timeout 180 bash /t/kernel.sh 2>&1 | grep -v 'info: using'
}
check(){ # simulator-detected errors that the client may not notice
  ! grep -E 'VIOLATION|TOGGLE MISMATCH|Guru Meditation|abort\(\)|assert failed' "$W/$1.out" | head -5 | grep .
}
rm -f "$W"/{proto,kernel}.{out,log}; jobs=()
for s in "$@"; do
  case $s in proto|kernel) ;; *) echo "unknown suite: $s"; exit 2;; esac
  ( trap 'kill "${pids[@]}" 2>/dev/null' EXIT; $s && check "$s" ) > "$W/$s.log" 2>&1 & jobs+=($!)
done
rc=0; n=0
for s in "$@"; do wait "${jobs[$n]}"; r=$?; n=$((n+1)); echo "=== $s: $([ $r = 0 ] && echo OK || { echo FAILED; })"; cat "$W/$s.log"; [ $r = 0 ] || rc=1; done
exit $rc
