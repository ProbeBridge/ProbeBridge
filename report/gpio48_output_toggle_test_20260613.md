# GPIO48 Output Toggle Test

Date: 2026-06-13

## Purpose

CH9/GPIO48 failed the static LA loopback test when GPIO27 was wired to GPIO48:

- expected `0x0200`
- actual `0x0000`

To distinguish a GPIO48 input path problem from a wiring or board-level issue, add a temporary GPIO pin test command so GPIO48 can be driven directly as an output and observed with DSLogic.

## Firmware Change

Added EP0 vendor request:

```text
HBPROBE_REQ_GPIO_PIN_TEST = 0x0F
```

Request encoding:

```text
wValue = GPIO number
wIndex = mode
         0: input, no pulls
         1: output low
         2: output high
```

The handler validates `gpio_num < GPIO_NUM_MAX`, configures the selected GPIO, and uses low drive strength (`GPIO_DRIVE_CAP_1`) for output testing.

## PC Tool Change

`hbprobe_bulk.py` now supports:

```bash
gpio-pin --gpio 48 --gpio-mode input|low|high
gpio-square --gpio 48 --frequency-hz 100 --seconds 30
```

`gpio-square` repeatedly sends high/low EP0 requests from the PC and restores the pin to input mode in a `finally` block.

Default settings are chosen for DSLogic visibility rather than speed:

```text
GPIO: 48
Frequency: 100 Hz
Duration: 30 s
```

## Build Result

Firmware build passed:

```text
Generated .../code/hbprobe/build/hbprobe.bin
hbprobe.bin binary size 0xb70a0 bytes. Smallest app partition is 0x100000 bytes. 0x48f60 bytes (29%) free.
Project build complete.
```

## Flash And Run Result

The earlier running firmware did not contain this EP0 GPIO command. Automatic reboot to ROM through the existing CMSIS-DAP bulk `boot-rom` command failed on macOS because claiming the DAP interface returned a pipe error.

An unclaimed direct bulk attempt also failed because macOS/libusb reported the active configuration as unavailable for endpoint lookup.

Manual ROM download mode was used. `/dev/cu.usbmodem11301` appeared and flashing completed successfully:

```text
Chip type:          ESP32-P4 (revision v1.3)
USB mode:           USB-OTG
MAC:                30:ed:a0:e3:49:09
Hash of data verified.
Hard resetting with a watchdog...
Done
```

After reset, the HB Probe USB vendor device re-enumerated and PyUSB found it consistently.

The GPIO48 square-wave command was run:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py gpio-square --gpio 48 --frequency-hz 100 --seconds 30
```

Command output:

```text
GPIO48 square wave: 100 Hz, 3000 cycles
GPIO48 restored to input
```

Expected DSLogic observation:

- GPIO48 toggles at approximately 100 Hz for about 30 seconds.
- If GPIO48 is observed toggling correctly, the earlier CH9 failure is likely on the LA input sampling/mux path or the GPIO27-to-GPIO48 test connection path.
- If GPIO48 does not toggle, check the GPIO48 pad/board routing or whether the pin is externally held.
