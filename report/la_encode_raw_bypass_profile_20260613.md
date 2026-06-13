# LA Encode RAW Bypass Profile - 2026-06-13

## Scope

Base commit: `029b8f7` (`la: use internal DMA USB aggregate buffers and harden stream ownership`).

Goal: reduce the remaining 1 MHz LA overflow caused by encode/RLE CPU cost, without changing the known-good PARLIO no-gap receive mode.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Encode Path Findings

The LA path receives PARLIO partial blocks into raw blocks, encodes each raw block in `hbprobe_la_encode_task()`, pushes encoded frames through the comp/sync queues, then the USB task aggregates encoded frames into internal DMA-capable USB IN buffers.

The previous fallback/raw-pack path was still entered only after attempting per-channel RLE. When RLE was not useful, fallback packing required another per-channel raw extraction pass. This made low-rate captures pay the RLE scan cost even when raw USB bandwidth was safe.

The host frame protocol was not changed:

- Frame header: 48 bytes.
- Channel header: 12 bytes per enabled channel.
- RAW channel payload: bit-packed channel-major samples with `HBPROBE_LA_ENCODING_RAW`.
- RLE channel payload: existing RLE run encoding with `HBPROBE_LA_ENCODING_RLE`.
- RAW fast path emits the existing RAW channel format, so host parser compatibility is preserved.

## Implementation

Added an internal compression policy enum:

- `HBPROBE_LA_COMP_AUTO`
- `HBPROBE_LA_COMP_RAW`
- `HBPROBE_LA_COMP_RLE`

Default is AUTO. Host command protocol was not changed in this patch.

AUTO behavior:

- `sample_rate_hz <= 2 MHz`: force RAW bypass.
- If raw/comp queue occupancy reaches 75%, force RAW for the next 64 blocks.
- Otherwise try RLE.

RAW fast path:

- Skips 16-channel RLE completely.
- Packs directly from BitScrambler group layout into the existing channel-major RAW frame format.
- Avoids the old per-sample fallback scan.

RLE path:

- Keeps the existing RLE format.
- If a channel falls back to RAW, it uses the same fast raw pack helper.

USB stop/drain fix:

- The USB task now flushes an already aggregated payload after `LA_STOP` as long as the USB interface is still open.
- This prevents the final encoded frame from being released and counted as `usb_overflow` at stop time.
- USB aggregate DMA block count was increased from 2 to 4 to reduce short-term USB backpressure. These buffers remain `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`.

## Mode Preservation

PARLIO no-gap mode was not changed:

- `on_partial_receive = hbprobe_la_parlio_partial_cb`
- `partial_rx_en = true`
- `indirect_mount = true`
- No `on_receive_done` conversion.
- No `receive_from_isr()` rearm path.

USB aggregate ownership and DMA-safe allocation remained in place:

- Aggregate USB buffers are internal DMA memory.
- Large comp/ring storage may remain in PSRAM.

## Status Counters Added

- `comp_policy_current`
- `comp_raw_frame_count`
- `comp_rle_frame_count`
- `comp_auto_raw_forced_count`
- `comp_auto_rle_attempt_count`
- `comp_rle_rejected_count`
- `raw_path_avg_us`
- `raw_path_max_us`
- `rle_path_avg_us`
- `rle_path_max_us`
- `compression_ratio_x1000`

Host `hbprobe_bulk.py` now prints a short compression summary after LA stop.

## Test Results

Build:

- Command: `idf.py build`
- Result: passed.
- Firmware size: `hbprobe.bin` `0xafd20`, app partition free `0x502e0`.

Hardware:

- ESP32-P4 board over HS USB.
- LA test pattern generated on GPIO26..29.
- Test command: `hbprobe_bulk.py la-capture-pattern --seconds 1 --pattern-mode alt-5a --pattern-frequency-hz 10000 -s 32768 --timeout-ms 2000 --quiet`

### 1 MHz Before/After

| Metric | Before (`029b8f7`) | After |
| --- | ---: | ---: |
| `rx_overflow` | 240 | 0 |
| `comp_overflow` | 140 | 0 |
| `usb_overflow` | 0 | 0 |
| `raw_ring_high_watermark` | 8 / 8 | 1 / 8 |
| `comp_ring_high_watermark` | 32 / 32 | 1 / 32 |
| `encode_avg_us` | ~1600 | 90 |
| `encode_max_us` | ~1934-2373 | 203 |
| `comp_policy_current` | n/a | 1 (`RAW`) |
| `comp_raw_frame_count` | n/a | 978 |
| `comp_rle_frame_count` | n/a | 0 |
| `compression_ratio_x1000` | n/a | 895 |
| `usb_stale_complete_count` | 0 | 0 |
| `usb_double_free_detected` | 0 | 0 |

1 MHz after summary:

- `raw_bytes=2002936`
- `compressed_bytes=2237664`
- `usb_bytes=2237664`
- `frames=978`
- `raw_path_avg_us=90`
- `raw_path_max_us=203`
- P4 to PC: 2.24 MB/s

### 2 MHz Boundary Test

| Metric | After |
| --- | ---: |
| `rx_overflow` | 0 |
| `comp_overflow` | 0 |
| `usb_overflow` | 0 |
| `raw_ring_high_watermark` | 1 / 8 |
| `comp_ring_high_watermark` | 23 / 32 |
| `encode_avg_us` | 90 |
| `encode_max_us` | 179 |
| `comp_raw_frame_count` | 1957 |
| `comp_rle_frame_count` | 0 |
| `usb_bytes` | 4477616 |

2 MHz passes, but the comp ring high watermark shows reduced margin.

### 5 MHz Exploration

| Metric | After |
| --- | ---: |
| `rx_overflow` | 1 |
| `comp_overflow` | 8 |
| `usb_overflow` | 0 |
| `raw_ring_high_watermark` | 8 / 8 |
| `comp_ring_high_watermark` | 32 / 32 |
| `encode_avg_us` | 123 |
| `encode_max_us` | 1493 |
| `raw_path_avg_us` | 100 |
| `rle_path_avg_us` | 886 |
| `comp_raw_frame_count` | 4743 |
| `comp_rle_frame_count` | 139 |
| `usb_bytes` | 10888016 |

At 5 MHz the next bottleneck is still encode/queue pressure during RLE attempts plus raw/comp queue saturation. USB did not overflow.

## Remaining Bottleneck

The 1 MHz target is fixed. At 5 MHz, AUTO initially tries RLE, and RLE blocks still cost close to 0.9 ms average with worst cases around 1.5 ms. Queue pressure then forces RAW, but the queues can already hit their limits. The next optimization should reduce or eliminate expensive RLE probes when recent RLE ratio is poor or queue pressure is rising.

## Recommended Next Patch

- Add a rolling compression-ratio/encode-time history to AUTO.
- Skip RLE for a longer cooldown when `rle_path_avg_us` exceeds the input block interval or when RLE ratio is not clearly beneficial.
- Consider increasing USB aggregate wait adaptively at higher raw rates to reduce transfer count, while preserving stop flush behavior.
- Keep PARLIO continuous RX mode unchanged until the software encode/USB path is fully characterized.
