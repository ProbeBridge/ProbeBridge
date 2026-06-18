# LA Counter16 Internal TX Payload Fix - 2026-06-19

## Goal

Fix HB LA counter validation so the 16 LA channels can capture a 16-bit counter source from 0 to 20MHz D0 counter frequency, with LA sample rate equal to `2 * counter_frequency`.

## Root Cause

The previous `counter16` / `counter15clk` hardware pattern payload was allocated from PSRAM. On ESP32-P4 PARLIO TX loop mode, large PSRAM loop payloads were observed to repeat only the first 8 counter samples.

Evidence before the fix:

| Pattern | Payload | Result |
| --- | ---: | --- |
| `counter14clk` | 32KB internal DMA | D0..D13 toggled correctly |
| `counter15clk` | 64KB PSRAM DMA | only D0..D2 toggled |
| `counter16` | 128KB PSRAM DMA | only D0..D2 toggled |

The HB raw buffer for `counter16` contained only two repeating 4-sample groups, matching the first 8 samples of the counter payload. This was not a DSView display issue and not a LA channel decode issue.

## Change

Changed `hbprobe_la_hw_pattern_prepare_counter_bits()` in `code/hbprobe/main/hbprobe_la.c`:

- before: `bits > 14` dynamic counter payload used `MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`
- after: all dynamic counter payloads use `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`

This only changes the diagnostic PARLIO TX waveform source. It does not change LA RX, BitScrambler, RLE, USB aggregation, or host LA protocol.

## Build And Flash

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`: pass
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`: pass

## Counter Capture Tests

Test command shape:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start --hw-kind counter16 --base-hz <2 * counter_freq>
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate <2 * counter_freq> \
  --payload-bytes 524288 \
  --target-bytes 131072 \
  --rx-bytes 32768 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --read-window first \
  --read-bytes 131072 \
  --sr-output <capture>.sr
```

Generated captures:

- `capture/counter16_sweep_20260619/hb_counter16_d0_1m_sample_2m.dsl`
- `capture/counter16_sweep_20260619/hb_counter16_d0_5m_sample_10m.dsl`
- `capture/counter16_sweep_20260619/hb_counter16_d0_10m_sample_20m.dsl`
- `capture/counter16_sweep_20260619/hb_counter16_d0_20m_sample_40m.dsl`

All four runs completed with:

- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `raw_mem_buffer_overflow=0`
- valid bounded direct-PSRAM raw-buffer capture
- all 16 channels moving

Representative 20MHz D0 / 40MS/s run:

| Channel | Expected |
| --- | ---: |
| D0 | 20MHz |
| D1 | 10MHz |
| D2 | 5MHz |
| D3 | 2.5MHz |
| D4..D15 | binary divide-by-two chain |

The captured 20MHz run has all 16 channels active. D0 measured about 19.9997MHz from edge intervals.

## Sampling Edge

The firmware uses `--rx-sample-edge neg` for this loopback.

IDF check:

- `PARLIO_SAMPLE_EDGE_NEG` is documented as falling-edge sampling.
- ESP32-P4 HAL sets clock invert when edge is `PARLIO_SAMPLE_EDGE_NEG`.

The positive-edge comparison produced large systematic decode errors, so falling edge remains the correct setting for this wiring.

## Remaining Note

Strict full-word binary counter validation can still show a small number of illegal words at multi-bit transition boundaries, especially at high speed. Example: `0xefff -> 0xf000` may briefly appear as an intermediate word when source/data-line skew is sampled around the transition aperture.

This is different from the original failure. The original failure had only three active channels because the TX source looped only the first 8 samples. After this fix, all 16 LA channels capture the expected divide-by-two counter waveforms.

For sample-accurate whole-word validation, use a Gray-code counter or add transition-aperture tolerant validation.

## Normal LA Regression

Normal 5MHz streaming capture was run after flashing:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_direct_pack_avg_us=66`
- PC throughput: about `11.38 MB/s`

