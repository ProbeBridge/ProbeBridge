# LA DSLogic Edge Check and Counter Frame Capture

Date: 2026-06-18

## Objective

Use the external DSLogic U2Pro16 and HB/P4 raw-buffer capture to confirm the PARLIO RX sampling edge, then capture one HB LA frame of the 20 MHz `counter16` pattern for visual comparison.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
  - Waveform output paths now add an `hb_` prefix by default, unless the basename already starts with `hb_` or `ds_`.
- `skill/hb-dslogic-capture/`
  - Added a local DSLogic U2Pro16 raw backend based on HBView/libsigrok4DSL.
  - The C helper is kept as a raw backend; the user-facing path is the Python wrapper.
- `skill/capture_dslogic_u2pro16.py`
  - New macOS wrapper that captures DSLogic raw data, converts it to sigrok `.sr`, and converts `.sr` to DSView `.dsl` by default.
  - DSLogic output paths receive a `ds_` prefix by default.

## Captures

External DSLogic capture:

- `capture/dslogic_gap_20260618/ds_counter16_ch5_7_1g_600k.sr`
- `capture/dslogic_gap_20260618/ds_counter16_ch5_7_1g_600k.dsl`
- `capture/dslogic_gap_20260618/ds_counter16_20m_16ch_one_frame_500m.sr`
- `capture/dslogic_gap_20260618/ds_counter16_20m_16ch_one_frame_500m.dsl`

HB/P4 raw-buffer captures:

- `capture/dslogic_gap_20260618/hb_counter16_edge_neg.sr`
- `capture/dslogic_gap_20260618/hb_counter16_edge_neg.dsl`
- `capture/dslogic_gap_20260618/hb_counter16_edge_pos.sr`
- `capture/dslogic_gap_20260618/hb_counter16_edge_pos.dsl`
- `capture/dslogic_gap_20260618/hb_counter16_20m_one_frame.raw`
- `capture/dslogic_gap_20260618/hb_counter16_20m_one_frame.sr`
- `capture/dslogic_gap_20260618/hb_counter16_20m_one_frame.dsl`

Capture files are intentionally not committed.

## Edge Result

- DSLogic CH5 was connected to GPIO39 / HB LA0.
- DSLogic CH7 was connected to the GPIO17 -> GPIO16 clock link.
- With `counter16 @ 20 MHz`, DSLogic measured:
  - CH5 / LA0: 10.000171 MHz, continuous, no gap detected.
  - CH7 / clock: 20.000876 MHz, continuous, no gap detected.
- CH5 data transitions are aligned near clock rising edges, so falling-edge RX sampling is the stable point.
- HB/P4 `--rx-sample-edge neg` captures D0/D1 as the expected 10 MHz / 5 MHz signals.
- HB/P4 `--rx-sample-edge pos` samples near the data transition and produces an incorrect D0 pattern.

Conclusion: current product-loopback external-clock raw-buffer capture should use `--rx-sample-edge neg`.

## One-Frame HB Capture

Command used:

```sh
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 20000000 \
  --seconds 0.02 \
  --payload-bytes 262144 \
  --target-bytes 131072 \
  --rx-bytes 32768 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --read-window first \
  --read-bytes 131072 \
  --output capture/dslogic_gap_20260618/hb_counter16_20m_one_frame.raw \
  --sr-output capture/dslogic_gap_20260618/hb_counter16_20m_one_frame.sr \
  --quiet
```

Result:

- `rx_overflow=0`
- `edata_out_of_range=0`
- `buffer_overflow=0`
- `raw_mem_capture_done=1`
- Readback: 131072 raw bytes = 65536 16-channel samples.
- DSView file: `capture/dslogic_gap_20260618/hb_counter16_20m_one_frame.dsl`

## Verification

- `cmake --build skill/hb-dslogic-capture/build`: passed.
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py skill/capture_dslogic_u2pro16.py`: passed.
