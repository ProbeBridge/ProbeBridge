# HBProbe TX/RX GPIO Wire Check - 2026-06-26

## Scope

This pass intentionally avoided PARLIO RX, BitScrambler, and any 40 MHz timing
test.  The purpose was only to confirm static board wiring between the ESP32-P4
TX testbench and the HBProbe RX board.

## Changes

- TX testbench firmware now supports direct GPIO debug commands:
  - `gpio <gpio|D0..D15|CLK> <input|low|high|toggle> [drive]`
  - `gpio-all <input|low|high|toggle> [drive]`
- The GPIO command stops PARLIO TX before configuring the pad, so the output
  matrix is not fighting the debug level.
- RX firmware already had `gpio-read` support through
  `HBPROBE_REQ_GPIO_PIN_READ`; no RX firmware change was required for this
  static wiring check.
- Added host tool:
  - `code/hbprobe/tools/hb_gpio_wire_check.py`

## Test Setup

- TX testbench port: `/dev/cu.usbmodem1401`
- RX HBProbe app device: `0d28:0205`
- TX GPIO drive: `1`
- Repeats per RX read: `3`
- Command:
  - `python3 code/hbprobe/tools/hb_gpio_wire_check.py --tb-port /dev/cu.usbmodem1401 --json-output /tmp/hb_gpio_wire_check.json`

The host script opens the TX serial port once, waits for the board to boot,
sends `gpio-all input`, then tests each TX line by driving low and high while
reading all expected RX GPIOs.

## Result

Static wiring check passed for all 17 lines:

| Signal | TX GPIO | RX GPIO | Result |
| --- | ---: | ---: | --- |
| D0 | 26 | 39 | PASS |
| D1 | 27 | 40 | PASS |
| D2 | 28 | 41 | PASS |
| D3 | 29 | 42 | PASS |
| D4 | 30 | 43 | PASS |
| D5 | 31 | 44 | PASS |
| D6 | 32 | 45 | PASS |
| D7 | 33 | 46 | PASS |
| D8 | 20 | 47 | PASS |
| D9 | 21 | 48 | PASS |
| D10 | 22 | 49 | PASS |
| D11 | 6 | 50 | PASS |
| D12 | 13 | 52 | PASS |
| D13 | 14 | 53 | PASS |
| D14 | 15 | 54 | PASS |
| D15 | 12 | 11 | PASS |
| CLK | 17 | 16 | PASS |

## Notes

- Opening the TX USB serial port can reset the TX board.  The host script keeps
  the serial port open for the full scan and sends `gpio-all input` after the
  boot settle delay.
- Floating RX inputs often read high.  The script therefore does not treat
  "high reads high" as sufficient; a match requires the RX GPIO to read low
  when the selected TX GPIO is low and high when it is high.
- This confirms static physical connectivity and expected GPIO numbering.  It
  does not validate signal integrity, sampling edge, PARLIO RX configuration,
  or BitScrambler output.

