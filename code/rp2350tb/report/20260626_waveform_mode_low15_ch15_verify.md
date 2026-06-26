# Waveform Mode Low-15 Verification

Date: 2026-06-26

## Scope

- Added HID-controlled `waveform16` mode.
- Host can clear/write the 65536-word DMA waveform buffer, then start PIO TX.
- Verified waveform output with logic analyzer wiring:
  - `CH0..CH14 = txd[0..14]`
  - `CH15 = tx_clk / IO22`

## Firmware And Host Changes

- `PARALLEL_TX_MODE_WAVEFORM16 = 2`
- HID `0x26 WAVE_WRITE`: writes up to 24 little-endian `uint16` samples per HID report.
- HID `0x27 WAVE_CLEAR`: fills the complete 65536-sample waveform buffer.
- `tools/waveform_hid.py`: uploads generated or file-backed waveform data and starts finite bursts.
- `tools/verify_waveform_capture.py`: verifies captures through sigrok `parallel` decoder by comparing decoded words with the expected waveform binary.

## Test Pattern

- Pattern: `low15_xor`
- TX frequency: `10 MHz`
- Firmware data-change edge: `falling`
- Decoder sampling edge: `rising`
- Expected image: `capture/waveform_low15_xor_expected.bin`

The first decoded low-15-bit words were:

```text
0x0000 0x1555 0x1556 0x1553 0x155c 0x1559 0x155a 0x1547
0x1540 0x154d 0x154e 0x154b 0x1574 0x1571 0x1572 0x157f
```

## Capture Evidence

Directory:

```text
capture/waveform_low15_ch15clk_20260626_122437
```

Files:

- `waveform_low15_xor_10mhz.sr`
- `waveform_low15_xor_10mhz.dsl`
- `waveform_low15_xor_10mhz.dsview_decoders.json`
- `waveform_low15_xor_10mhz.waveform_verify.json`
- `waveform_low15_xor_10mhz.waveform_decode.csv`

The `.dsl` embeds DSView parallel decoder configuration:

```text
clk = CH15
d0..d14 = CH0..CH14
clock_edge = rising
```

Here `clock_edge` is the decoder sampling edge. The firmware data-change edge for this test was `falling`.

## Result

`tools/verify_waveform_capture.py` was run with `--decode-method sigrok`, so the comparison used sigrok's `parallel` decoder.

```json
{
  "decode_method": "sigrok",
  "sample_count": 1999680,
  "decoded_edges": 65537,
  "best_alignment": {
    "skip_edges": 1,
    "expected_start": 0,
    "checked": 65536,
    "errors": 0
  },
  "pass": true
}
```

The first trigger edge is skipped as alignment; the following 65536 decoded waveform samples match the host-uploaded expected binary with zero mismatches.

## Build

Firmware build passed:

```text
.\build.ps1
ninja: no work to do.
build/pico2/parallel_tx_hid.uf2
```
