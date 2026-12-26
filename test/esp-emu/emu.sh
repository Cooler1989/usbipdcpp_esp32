#!/bin/bash
# Start the test firmware in esp-emu: emu.sh <tag> <usbip-port> <http-port> <uart1-port> <seconds>
# Output goes to work/<tag>.out. The emulator is taken from $ESP_EMU or PATH.
set -euo pipefail
W=$(cd "$(dirname "$0")" && pwd)/work
echo '{"autoupdate": false}' > "$W/emu.json"
cp "$W/fw/build/merged.bin" "$W/$1.bin"   # the emulator writes flash changes back to this file
exec "${ESP_EMU:-esp-emu}" --config "$W/emu.json" --chip esp32p4 --firmware "$W/$1.bin" \
  --elf "$W/fw/build/usbipdcpp_esp32.elf" \
  --net "user,net=10.0.2.0/24,hostfwd=tcp:127.0.0.1:$2-:3240,hostfwd=tcp:127.0.0.1:$3-:80" \
  --uart1-tcp "127.0.0.1:$4" --timeout "$5s" > "$W/$1.out" 2>&1
