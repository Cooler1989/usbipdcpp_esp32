# ESP32-P4 tests in esp-emu

Runs the P4 firmware in [esp-emu](https://github.com/espressif/esp-emulator) and tests the USB/IP
server from this machine. No board is needed.

The firmware's own Ethernet support provides the network. esp-emu does not emulate a USB host, so the
test build adds the `emu_test` component. It replaces the lowest USB layer (`hcd_*`, using the
linker's `--wrap`) with a simulated host controller and one high-speed device: a 1 MiB USB disk, bulk
loopback, interrupt and isochronous endpoints. The ESP-IDF USB stack above it and this project's
server run unmodified.

`build.sh` adds it to a copy in `work/` (ignored by git). Normal firmware builds are not affected.

## Running

Needs Docker, `rsync`, Python 3 and esp-emu (tested with 1.6.0).

```bash
./build.sh                              # build in the espressif/idf:release-v5.5 container
export ESP_EMU=/path/to/esp-emu         # not needed if it is on PATH
./run.sh proto                          # raw USB/IP protocol tests
./run.sh kernel                         # Linux vhci_hcd, usb-storage and libusb
./run.sh                                # both, in parallel
```

**`kernel` attaches the simulated USB device to your own machine** from a privileged container, then
detaches it. It only writes to a disk with the simulated disk's model name and size. Load the driver
first with `sudo modprobe vhci_hcd`. If a run is interrupted, check `usbip port` and detach.

`client/leak.py` measures heap loss per connection. Start an emulator with `emu.sh` first:

```bash
./emu.sh leak 3244 18084 5560 100 &
PORT=3244 python3 client/usbip_client.py    # waits until the server is ready
PORT=3244 python3 client/leak.py work/leak.out
```

## Results (2026-12-26, IDF v5.5.7-311)

| | `b63f1a1` | with the `Esp32DeviceHandler` fixes |
|---|---|---|
| `proto` | 23 of 27 | 27 of 27 |
| `kernel` | disk never appears | all pass, 6 of 6 re-attaches |

The roughly 230 bytes of heap that each attach/detach used to lose came from `std::shared_mutex`
and are fixed in `Esp32Server.cpp`.

## Limits

- No real USB hardware, signal timing, hubs, Ethernet hardware or Wi-Fi. Speeds mean nothing for a real board.
- Data toggles follow a model written for this test, where the device resets its toggles on
  SET_CONFIGURATION. An FT2232H on a real ESP32-P4 does not. The firmware handles both by not forwarding
  the repeated request. A USB drive has not been tried on a board with this change.
- CPU cache effects are not emulated. Stale cache lines overwriting received USB data only showed up on
  a real ESP32-P4.
