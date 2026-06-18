# LA live PRLE product-path validation - 2026-06-18

## Context

Base commit: `f534d8c la: remap product markers and verify word rle`

Goal: validate the live path after the synthetic word-RLE benchmark:

`PARLIO RX -> BitScrambler -> internal DMA payload -> PRLE encode -> PSRAM fixed block ring -> fake LA USB stream`

This round did not change firmware code. It used the current local product/old-wiring profile and external RX clock wiring:

- `GPIO17 -> GPIO16` as external RX clock
- LA data wiring unchanged from the local product profile
- `direct-internal-block`
- `payload-bytes=193920` (`32320 x 5` direct blocks)
- `psram-buffer-bytes=8388608`
- `fake-usb-stream`, `stream-ep-count=2`
- `sample-rate=40000000`, `active-channels=16`

Logs are under:

`capture/live_prle_product_path_20260618/`

## Results

### Direct-internal-block, 40 MHz, positive edge

| Pattern | Overflow | Frames | RLE/RAW | Encode avg/max | Total avg/max | Backend | Fake USB |
|---|---:|---:|---:|---:|---:|---|---:|
| density-lowclk | raw=0 encode=0 psram=0 | 2475 | 0 / 2475 | 119 / 668 us | 180 / 755 us | stage_acq 10 / 395 us | 128.394 MB/s |
| density-mixedclk | raw=0 encode=0 psram=0 | 2475 | 0 / 2475 | 118 / 506 us | 181 / 776 us | stage_acq 14 / 263 us | 128.184 MB/s |
| density-highclk | raw=22237 encode=0 psram=231 | 884 | 0 / 884 | 125 / 562 us | 869 / 3700 us | stage_acq 1187 / 3433 us | 45.954 MB/s |

### Direct-internal-block, 40 MHz, negative edge

| Pattern | Overflow | Frames | RLE/RAW | Encode avg/max | Total avg/max | Backend | Fake USB |
|---|---:|---:|---:|---:|---:|---|---:|
| density-lowclk | raw=19892 encode=0 psram=207 | 1253 | 0 / 1253 | 123 / 1164 us | 349 / 3725 us | stage_acq 825 / 3458 us | 64.426 MB/s |
| density-mixedclk | raw=0 encode=0 psram=0 | 2475 | 0 / 2475 | 118 / 513 us | 180 / 775 us | stage_acq 13 / 260 us | 128.416 MB/s |
| density-highclk | raw=0 encode=0 psram=0 | 2475 | 0 / 2475 | 118 / 522 us | 181 / 776 us | stage_acq 13 / 243 us | 128.408 MB/s |

### Control: direct-internal-pair, density-lowclk, 40 MHz, positive edge

- `raw_overflow=6606`, `encode_overflow=0`, `psram_overflow=0`
- `rle_frames=0`, `raw_frames=417`, `rle_mask=0x0000`, `raw_mask=0x00ff`
- `entropy_precheck_count=3336`
- `entropy_precheck_raw_forced_count=3336`
- `entropy_precheck_rle_allowed_count=0`
- `profile_group_raw_fast_count=417`

This confirms the same live input is currently classified as all-RAW by the entropy precheck. The block path is not proving pair/quad RLE on these density patterns.

## Interpretation

The `direct-internal-block` live path can sustain 40 MHz x 16ch when the frame is emitted as group RAW:

- clean runs complete 2475 frames with no raw/encode/PSRAM overflow
- total block worker time is about 180 us average for a 404 us block interval
- encode time is about 118 us average
- fake 2-EP stream drains PSRAM blocks at about 128 MB/s

However, this is not yet proof that the production mixed RAW/RLE path works at 40 MHz. In these runs:

- `rle_frames=0`
- `raw_mask=0x00ff`
- per-pair RLE emit counters are not exercised in `direct-internal-block`
- `direct-internal-pair` control also reports all pairs forced to RAW by entropy

The synthetic benchmark at `6629f27` remains the current proof that the optimized pair/quad word-RLE kernels can meet the 40 MHz block interval:

- pair dual entropy: about 203 us per 32 KB block
- quad dual entropy: about 88 us per 32 KB block

The live product path still needs a validation mode that prevents the all-RAW fast path from hiding the RLE path.

## Product Implication

The product definition should stay:

- low/mixed entropy: PRLE stream or PRLE PSRAM block ring
- high entropy: direct raw-buffer bounded capture, stop when PSRAM budget is reached, then upload saved data

This round supports the high-entropy raw/block infrastructure, but the PRLE mixed path still needs live validation.

## Next Step

Add a benchmark-only switch for `la-parlio-rle-psram-bench`:

- force pair/quad RLE attempt, bypassing entropy raw-force for validation
- keep normal product entropy behavior unchanged
- report per-pair/quad RLE masks, aborts, frame size, and overflow

Then rerun:

- 40 MHz `density-lowclk`
- 40 MHz `density-mixedclk`
- 40 MHz generated low-density/static/pwm source
- compare `direct-internal-block` vs synthetic pair/quad RLE timing

If forced RLE passes, re-enable entropy and tune the precheck so low-density sources are not incorrectly sent to all-RAW.
