# LA BitScrambler Static Loopback Validation

Date: 2026-06-13

## Goal

Add a low-risk hardware validation step for the PARLIO RX plus BitScrambler reorder path before moving to dynamic waveform tests. The validation drives four fixed P4 GPIO outputs into accessible LA input channels, captures through the existing PARLIO RX debug path, decodes the BitScrambler result, and checks that the selected channel bits are stable and correctly ordered.

This test is intentionally static. It verifies:

- EP0 LA vendor control path is working without claiming the bulk interface on macOS.
- PARLIO RX can capture a buffer.
- RX BitScrambler hardware output can be read back by the debug capture path.
- PC-side decode maps reordered channel-major data back to sample words.
- Channel 2..5 ordering is correct for two complementary masks.

It does not yet validate edge timing, high-rate input integrity, or long streaming compression.

## Firmware Changes

New vendor requests:

- `HBPROBE_REQ_LA_LOOPBACK_SET` (`0x38`)
- `HBPROBE_REQ_LA_LOOPBACK_INFO` (`0x39`)

Loopback outputs are fixed for this bring-up step. GPIO24 and GPIO25 are used by USB or are not brought out on the current board, so the physical validation uses GPIO26..29 as LA inputs:

| Loopback output | GPIO | LA input |
| --- | ---: | --- |
| bit 0 | GPIO45 | CH2 / GPIO26 |
| bit 1 | GPIO46 | CH3 / GPIO27 |
| bit 2 | GPIO47 | CH4 / GPIO28 |
| bit 3 | GPIO48 | CH5 / GPIO29 |

`la-loopback-set --loopback-mask N` configures GPIO45..48 as push-pull outputs and drives bit `i` from mask bit `i`.

`la-loopback-off` returns GPIO45..48 to input mode.

`la-loopback-info` returns the enabled state, active mask, and GPIO assignment.

Note: GPIO48 is also used by the SWD stage marker path in the current debug firmware. Do not run SWD timing tests while LA loopback is enabled.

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

For this four-wire validation use `--compare-mask 0x003c` so unrelated floating LA channels are ignored. The expected value is the loopback output mask shifted left by 2 because the wires enter LA channels 2..5.

## Required Wiring

Before running the validation, connect:

| P4 output | P4 LA input |
| --- | --- |
| GPIO45 | GPIO26 |
| GPIO46 | GPIO27 |
| GPIO47 | GPIO28 |
| GPIO48 | GPIO29 |

No DSLogic wiring is required for this first static loopback check. If an external analyzer is attached later, connect analyzer GND to P4 GND.

## Validation Commands

After flashing this firmware:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-loopback-set --loopback-mask 0x5
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-debug-reorder --sample-rate-hz 1000000 --expected-static-mask 0x0014 --compare-mask 0x003c --preview-samples 16

code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-loopback-set --loopback-mask 0xa
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py la-debug-reorder --sample-rate-hz 1000000 --expected-static-mask 0x0028 --compare-mask 0x003c --preview-samples 16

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
hbprobe.bin binary size 0xb7070 bytes. Smallest app partition is 0x100000 bytes. 0x48f90 bytes (29%) free.
Project build complete.
```

The first build attempt inside the restricted sandbox failed because `psutil` could not call macOS `sysctl()` to enumerate processes. Re-running the same build with the approved local ESP-IDF environment completed successfully.

## Flash Status

Flash was not performed in this step because no ROM download serial port was visible:

```text
/dev/cu.Bluetooth-Incoming-Port
/dev/cu.debug-console
```

When `/dev/cu.usbmodem...` appears again, flash with:

```bash
cd code/hbprobe
source /Users/franklong/esp/esp-idf/export.sh
idf.py -p /dev/cu.usbmodemXXXX flash
```

## Next Step

Once this firmware is flashed, run the static 0x5 and 0xa loopback tests through LA channels 2..5. If both pass, the next validation should replace static outputs with a controlled low-rate pattern source and confirm BitScrambler channel ordering across transitions.
