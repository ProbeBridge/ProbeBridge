# LA BitScrambler Static Loopback Validation

Date: 2026-06-13

## Goal

Add a low-risk hardware validation step for the PARLIO RX plus BitScrambler reorder path before moving to dynamic waveform tests. The validation drives four fixed P4 GPIO outputs into the first four LA input channels, captures through the existing PARLIO RX debug path, decodes the BitScrambler result, and checks that the selected channel bits are stable and correctly ordered.

This test is intentionally static. It verifies:

- EP0 LA vendor control path is working without claiming the bulk interface on macOS.
- PARLIO RX can capture a buffer.
- RX BitScrambler hardware output can be read back by the debug capture path.
- PC-side decode maps reordered channel-major data back to sample words.
- Channel 0..3 ordering is correct for two complementary masks.

It does not yet validate edge timing, high-rate input integrity, or long streaming compression.

## Firmware Changes

New vendor requests:

- `HBPROBE_REQ_LA_LOOPBACK_SET` (`0x38`)
- `HBPROBE_REQ_LA_LOOPBACK_INFO` (`0x39`)

LA input channels now use GPIO39..54:

| LA channel | ESP32-P4 IO |
| ---: | ---: |
| CH0 | GPIO39 |
| CH1 | GPIO40 |
| CH2 | GPIO41 |
| CH3 | GPIO42 |
| CH4 | GPIO43 |
| CH5 | GPIO44 |
| CH6 | GPIO45 |
| CH7 | GPIO46 |
| CH8 | GPIO47 |
| CH9 | GPIO48 |
| CH10 | GPIO49 |
| CH11 | GPIO50 |
| CH12 | GPIO51 |
| CH13 | GPIO52 |
| CH14 | GPIO53 |
| CH15 | GPIO54 |

Loopback outputs are fixed to GPIO26..29 for this bring-up step:

| Loopback output | GPIO | LA input |
| --- | ---: | --- |
| bit 0 | GPIO26 | CH0 / GPIO39 |
| bit 1 | GPIO27 | CH1 / GPIO40 |
| bit 2 | GPIO28 | CH2 / GPIO41 |
| bit 3 | GPIO29 | CH3 / GPIO42 |

`la-loopback-set --loopback-mask N` configures GPIO45..48 as push-pull outputs and drives bit `i` from mask bit `i`.

`la-loopback-off` returns GPIO45..48 to input mode.

`la-loopback-info` returns the enabled state, active mask, and GPIO assignment.

Note: GPIO45..48 and GPIO53 are referenced by disabled debug macros in `main.c`. Keep `HBPROBE_TRACE_GPIO_ENABLE` and `HBPROBE_PIN_TOGGLE_TEST` disabled when using the GPIO39..54 LA pinmap.

The previous `BOARD_DEFAULT_LOW_GPIO` assignment on GPIO51 is disabled because GPIO51 is now LA CH12.

## PC Tool Changes

`hbprobe_bulk.py` now supports:

- `la-loopback-set`
- `la-loopback-off`
- `la-loopback-info`
- `la-debug-reorder --expected-static-mask VALUE --compare-mask MASK`

The static compare checks every decoded sample:

```text
((actual ^ expected_static_mask) & compare_mask) == 0
```

For this four-wire validation use `--compare-mask 0x000f` so unrelated floating LA channels are ignored.

## Required Wiring

Before running the validation, connect:

| P4 output | P4 LA input |
| --- | --- |
| GPIO26 | GPIO39 |
| GPIO27 | GPIO40 |
| GPIO28 | GPIO41 |
| GPIO29 | GPIO42 |

No DSLogic wiring is required for this first static loopback check. If an external analyzer is attached later, connect analyzer GND to P4 GND.

## Validation Commands

After flashing this firmware:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-loopback-set --loopback-mask 0x5
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-debug-reorder --sample-rate-hz 1000000 --expected-static-mask 0x0005 --compare-mask 0x000f --preview-samples 16

code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-loopback-set --loopback-mask 0xa
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-debug-reorder --sample-rate-hz 1000000 --expected-static-mask 0x000a --compare-mask 0x000f --preview-samples 16

code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-loopback-off
```

Expected result:

- both `la-loopback-set` commands print loopback info with `enabled: 1`
- each capture reports `captured_len=2048`, `overflow=0`, and `last_error=0`
- each static compare reports `OK`

## Build Result

Firmware build passed with ESP-IDF 6.2:

```text
Generated .../code/hbprobe/build/hbprobe.bin
hbprobe.bin binary size 0xb6fb0 bytes. Smallest app partition is 0x100000 bytes. 0x49050 bytes (29%) free.
Project build complete.
```

The first build attempt inside the restricted sandbox failed because `psutil` could not call macOS `sysctl()` to enumerate processes. Re-running the same build with the approved local ESP-IDF environment completed successfully.

## Flash And Test Result

Initial flash was not performed in the earlier step because no ROM download serial port was visible:

```text
/dev/cu.Bluetooth-Incoming-Port
/dev/cu.debug-console
```

After reconnecting in ROM download mode, `/dev/cu.usbmodem11301` appeared and the GPIO39..54 build was flashed successfully:

```text
Chip type:          ESP32-P4 (revision v1.3)
USB mode:           USB-OTG
MAC:                30:ed:a0:e3:49:09
Hash of data verified.
Hard resetting with a watchdog...
Done
```

After reset, macOS enumerated:

```text
HB Probe Basic
VID:PID 0d28:0205
USB speed: 480 Mbit/s
Serial: 0001A0000000
```

PyUSB access required running outside the restricted sandbox. Without the elevated USB permission, `usb.core.find()` returned no devices even though `ioreg` showed the device.

LA status after flashing:

```text
state=0
sample_rate_hz=10000000
channel_mask=0xffff
last_error=0
```

Static loopback `0x5` result:

```text
loopback: enabled=1 value_mask=5 gpio0=26 gpio1=27 gpio2=28 gpio3=29
captured_len=2048 captured=1 overflow=0 last_error=0
decoded samples=1024
preview: 0x0005 repeated
expected static mask 0x0005 under compare mask 0x000f: OK over 1024 samples
```

Static loopback `0xa` result:

```text
loopback: enabled=1 value_mask=10 gpio0=26 gpio1=27 gpio2=28 gpio3=29
captured_len=2048 captured=1 overflow=0 last_error=0
decoded samples=1024
preview: 0x000a repeated
expected static mask 0x000a under compare mask 0x000f: OK over 1024 samples
loopback disabled after test
```

Static loopback CH4..CH7 result with GPIO26..29 connected to GPIO43..46:

```text
0x5 pattern:
expected static mask 0x0050 under compare mask 0x00f0: OK over 1024 samples
captured_len=2048 captured=1 overflow=0 last_error=0
preview: 0x0050 repeated

0xa pattern:
expected static mask 0x00a0 under compare mask 0x00f0: OK over 1024 samples
captured_len=2048 captured=1 overflow=0 last_error=0
preview: 0x00a0 repeated

loopback disabled after test
```

Static loopback CH8..CH11 result with GPIO26..29 connected to GPIO47..50:

```text
0x5 pattern:
expected static mask 0x0500 under compare mask 0x0f00: OK over 1024 samples
captured_len=2048 captured=1 overflow=0 last_error=0
preview: 0x050e repeated

0xa pattern:
expected static mask 0x0a00 under compare mask 0x0f00: FAILED at sample 0
actual=0x0800 compare_mask=0x0f00 diff=0x0200
captured_len=2048 captured=1 overflow=0 last_error=0
preview: 0x0800 repeated
```

Per-wire isolation for CH8..CH11:

| Output GPIO | Input GPIO | LA channel | Expected | Result |
| ---: | ---: | ---: | ---: | --- |
| GPIO26 | GPIO47 | CH8 | `0x0100` | PASS |
| GPIO27 | GPIO48 | CH9 | `0x0200` | FAIL, actual `0x0000` |
| GPIO28 | GPIO49 | CH10 | `0x0400` | PASS |
| GPIO29 | GPIO50 | CH11 | `0x0800` | PASS |

The failure is isolated to the GPIO27 to GPIO48 path. GPIO48/LA CH9 should be checked for a loose jumper, wrong pin, board routing issue, or unintended alternate use before continuing to CH12..CH15. Loopback was disabled after the isolation tests.

Follow-up after GPIO48 output and input readback diagnostics:

```text
GPIO48 output pad was observed externally by DSLogic.
GPIO27 -> GPIO48 normal GPIO input readback passed: low_read=0 high_read=1.
CH9 LA re-test passed: expected static mask 0x0200 under compare mask 0x0f00.
CH8..CH11 group re-test passed for 0x0500 and 0x0a00.
```

Updated conclusion: the earlier CH9 failure did not reproduce after reflashing and reinitializing GPIO states. It was likely caused by transient GPIO48 state/configuration pollution from output/toggle diagnostics or incomplete restoration to input mode, not by a persistent hardware wiring or PARLIO mapping failure.

Static loopback CH12..CH15 result with GPIO26..29 connected to GPIO51..54:

```text
0x5 pattern:
expected static mask 0x5000 under compare mask 0xf000: FAILED at sample 0
actual=0x4000 compare_mask=0xf000 diff=0x1000
captured_len=2048 captured=1 overflow=0 last_error=0
preview: 0x4000 repeated
```

Per-wire isolation for CH12..CH15:

| Output GPIO | Input GPIO | LA channel | Expected | Result |
| ---: | ---: | ---: | ---: | --- |
| GPIO26 | GPIO51 | CH12 | `0x1000` | FAIL, actual `0x0000` |
| GPIO27 | GPIO52 | CH13 | `0x2000` | PASS |
| GPIO28 | GPIO53 | CH14 | `0x4000` | PASS |
| GPIO29 | GPIO54 | CH15 | `0x8000` | PASS |

GPIO26 -> GPIO51 normal GPIO input readback was also retried:

```text
GPIO26->GPIO51 low_read=0 high_read=0
GPIO26 and GPIO51 restored to input
```

Manual contact retry produced the same GPIO input readback result:

```text
GPIO26->GPIO51 low_read=0 high_read=0
GPIO26 and GPIO51 restored to input
```

The user noted that GPIO51 was being contacted by hand with a DuPont wire. Since GPIO51 fails both normal GPIO input readback and LA/PARLIO capture while GPIO52..54 pass, the current evidence points to an ineffective GPIO26->GPIO51 physical contact, wrong GPIO51 test point, or GPIO51 being externally held low. It does not yet prove a PARLIO CH12 mapping defect.

Final retry after the RGB LED was removed and the GPIO51 test connection was corrected:

```text
GPIO26->GPIO51 low_read=0 high_read=1
GPIO26 and GPIO51 restored to input

CH12 single-wire:
expected static mask 0x1000 under compare mask 0xf000: OK over 1024 samples
preview: 0x1000 repeated

CH12..CH15 0x5 pattern:
expected static mask 0x5000 under compare mask 0xf000: OK over 1024 samples
preview: 0x5000 repeated

CH12..CH15 0xa pattern:
expected static mask 0xa000 under compare mask 0xf000: OK over 1024 samples
preview: 0xa000 repeated

loopback disabled after test
```

Updated conclusion: CH12/GPIO51 is functional after removing the RGB LED conflict and correcting the GPIO51 connection. All 16 LA channels now pass the static loopback pinmap validation.

## Next Step

The static 0x5 and 0xa loopback tests through LA channels 0..3, 4..7, 8..11, and 12..15 now pass. The next validation should replace static outputs with a controlled low-rate pattern source and confirm BitScrambler channel ordering across transitions.
