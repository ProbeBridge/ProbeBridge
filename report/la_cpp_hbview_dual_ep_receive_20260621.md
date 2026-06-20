# LA C++/HBView Dual-EP Receive Progress - 2026-06-21

## Scope

This task split 40 MHz counter continuity out of functional-path validation and
implemented the PC-side C++ PRLE two-EP receive path based on the working Python
reader. No ESP32-P4 firmware hot path was changed.

## Files Changed

- `code/hbprobe/tools/hb_prle_stream_rx.cpp`
- `docs/hb_probe_node_product_spec.md`

HBView-side receive fixes are recorded in the HBView repository report:

- `/Users/franklong/esp/HBView/report/hbview_prle_dual_ep_ordered_receive_20260621.md`

## Product Spec Update

`40 MHz counter/gray continuity` is now explicitly treated as LA input
reliability qualification, not the main software functional-path acceptance
test.

Functional path validation now means:

- PRLE/raw-buffer path starts cleanly.
- No firmware overflow/error for the selected product mode.
- PRLE block sequence is complete after PC-side two-EP sorting.
- USB readout has no invalid headers, missing blocks, or duplicate blocks.
- Captured data is preserved to the reported bounded depth/stop reason.

Input reliability qualification now means:

- Counter/gray continuity.
- Channel-to-pin ordering.
- Sampling edge margin.
- Drive strength, ringing, crosstalk, ground return, and wiring/PCB SI margin.

On the current jumper-wire development setup, a 40 MHz continuity failure with a
clean PRLE block stream should be reported as input reliability unqualified or
failed, not automatically as a PRLE/USB/PSRAM path failure.

## C++ CLI Implementation

`hb_prle_stream_rx.cpp` now implements a standalone libusb C++ PRLE stream
receiver:

- Uses LA interface 4.
- Reads both LA IN endpoints, EP85 and EP86.
- Uses libusb async transfers with configurable per-EP depth.
- Preserves per-EP transfer completion order before parsing.
- Reassembles PRLE blocks split across USB transfers.
- Keeps last 3 bytes when searching for split magic words.
- Parses PRLE block headers and payload lengths.
- Tracks sequence order before and after sorting.
- Optionally writes sorted PRLE blocks to a file with `--output`.

The parser does not discard valid early nonzero sequence blocks simply because
they arrive before sequence 0. Raw arrival-order gaps are counted as diagnostic
`sequence_errors`; final capture integrity is based on sorted sequence checks:

- `missing=0`
- `sorted_errors=0`
- `duplicates=0`
- `bad_headers=0`
- `invalid_payload=0`

## Build

Build command:

```bash
c++ -std=c++17 -Wall -Wextra -O2 $(pkg-config --cflags libusb-1.0) \
  code/hbprobe/tools/hb_prle_stream_rx.cpp \
  $(pkg-config --libs libusb-1.0) \
  -o /tmp/hb_prle_stream_rx
```

Result: passed.

## Hardware Smoke Tests

Testbench source was controlled through the macOS workflow script on
`/dev/cu.usbmodem11401`.

### 1 MHz / 4ch PRLE Smoke

Command:

```bash
/tmp/hb_prle_stream_rx --sample-rate 1000000 --seconds 0.2 \
  --enabled-mask 0x000f --raw-mask 0 --chunk 512 \
  --async-depth 8 --drain-ms 1500
```

Result:

- exit code: 0
- blocks: 2
- sequences: 2
- missing: 0
- sorted_errors: 0
- bad_headers: 0
- invalid_payload: 0
- EP85 bytes: 616
- EP86 bytes: 616

### 40 MHz / 7ch PRLE Smoke

Command:

```bash
/tmp/hb_prle_stream_rx --sample-rate 40000000 --seconds 0.2 \
  --enabled-mask 0x007f --raw-mask 0 --chunk 512 \
  --async-depth 8 --drain-ms 5000 \
  --output capture/hb_prle_cpp_40m7ch_20260621.prle
```

Result:

- exit code: 0
- blocks: 74
- payload bytes: 4,271,490
- total USB bytes: 4,276,226
- sequences: 74
- missing: 0
- sorted_errors: 0
- bad_headers: 0
- invalid_payload: 0
- short blocks: 0
- async errors: 0
- raw arrival `sequence_errors`: 49

The raw arrival `sequence_errors` are expected when two endpoints complete out
of global sequence order. Sorted sequence integrity is clean.

## Current Limitations

- The C++ tool is currently built manually with `pkg-config` and is not yet
  wired into a project build target.
- This validates PRLE block transport integrity, not 40 MHz input continuity.
- Sample-level counter/gray continuity remains a separate input reliability
  qualification task.

## Next Work

1. Add a normal build target/install path for `hb_prle_stream_rx.cpp`.
2. Reuse the C++ receive core in HBView where practical.
3. Add sample-level PRLE decode/continuity verification as a PC-side validation
   step.
4. Keep 40 MHz counter continuity under input reliability qualification until
   product-board SI/PI is available.
