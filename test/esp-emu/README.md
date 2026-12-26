# ESP32-P4 tests in esp-emu

Runs the P4 firmware in [esp-emu](https://github.com/espressif/esp-emulator) and tests the USB/IP
server from this machine. No board is needed.

esp-emu does not emulate a USB host or (without a second emulated chip) Wi-Fi, so the test build adds
the `emu_test` component:

- `hcd_sim.c` replaces the lowest USB layer (`hcd_*`, using the linker's `--wrap`) with a simulated host
  controller and one high-speed device: a 1 MiB USB disk, bulk loopback, interrupt and isochronous
  endpoints. The ESP-IDF USB stack above it and this project's server run unmodified.
- `eth_up.c` starts the P4 Ethernet port (IP101 PHY, reset on GPIO 51).

`build.sh` adds these to a copy in `work/` (ignored by git). Normal firmware builds are not affected.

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
./emu.sh leak 3244 18084 5560 100 &     # wait for "ETH got ip" in work/leak.out
PORT=3244 python3 client/leak.py work/leak.out
```

## Results (2026-12-26, IDF v5.5.7-311)

| | `b63f1a1` | with the `Esp32DeviceHandler` fixes |
|---|---|---|
| `proto` | 23 of 27 | 27 of 27 |
| `kernel` | disk never appears | all pass, 6 of 6 re-attaches |

Known and not fixed: each attach/detach loses roughly 230 bytes of heap. The suspected cause, not
confirmed, is that the per-session `std::mutex` objects are never freed by this toolchain.

## Limits

- No real USB hardware, signal timing, hubs or Wi-Fi. Speeds mean nothing for a real board.
- Data toggles follow a model written for this test. The simulated disk fails without the toggle fix,
  while the main README lists USB flash drives as working on real hardware, so the model may be
  stricter than real devices. Confirm on a board by re-attaching a USB drive several times.
