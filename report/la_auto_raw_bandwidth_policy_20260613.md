# LA AUTO Raw Bandwidth Policy - 2026-06-13

## Scope

Base commit: `6c3141e` (`la: bypass rle on raw-safe capture rates`).

Goal: avoid wasting CPU on RLE trial when RAW output bandwidth is safe, especially at 5 MHz. This patch does not change the PARLIO no-gap RX mode and does not implement PARLIO zero-copy/DMA ownership redesign.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## AUTO Decision Logic

The old AUTO rule forced RAW only when `sample_rate_hz <= 2 MHz`. Above that, AUTO could attempt RLE until queue pressure triggered a RAW cooldown.

The new AUTO rule estimates RAW payload bandwidth from the active channel count:

```text
estimated_raw_bytes_per_sec = ceil(sample_rate_hz * active_channel_count / 8)
```

For the current default 16-channel LA mode this is:

```text
estimated_raw_bytes_per_sec = sample_rate_hz * 2
```

AUTO constants:

- `HBPROBE_LA_AUTO_RAW_SAFE_BYTES_PER_SEC = 20 * 1024 * 1024`
- RLE attempt allowed only when estimated RAW payload bandwidth is above that limit.
- RLE attempt also requires raw and comp ring occupancy below 50%.
- If raw or comp ring occupancy exceeds 75%, AUTO forces RAW for 128 blocks.

Counters added:

- `estimated_raw_bytes_per_sec`
- `auto_raw_safe_limit_bytes_per_sec`
- `comp_auto_raw_bandwidth_forced_count`
- `comp_auto_raw_pressure_forced_count`
- `comp_auto_raw_cooldown_count`
- `comp_rle_attempt_count`
- `comp_rle_early_abort_count`

Existing `comp_auto_raw_forced_count` remains the total forced-RAW counter.

## RLE Early Abort

RLE encoding now aborts early if the already encoded payload reaches 90% of the equivalent RAW payload size. On early abort, the frame is regenerated with the existing RAW fast path and the host protocol remains unchanged.

This is mainly for future rates above the RAW-safe threshold. The 1/2/5 MHz tests below all use RAW by the bandwidth rule, so they do not exercise RLE early abort.

## USB Aggregation Tuning

5 MHz RAW removed encode/RLE pressure, but exposed comp-ring backpressure with 8 KB USB aggregate buffers. The USB aggregate payload buffer remains internal DMA memory, but is now:

- `HBPROBE_LA_USB_BLOCK_SIZE = 16384`
- `HBPROBE_LA_USB_BLOCK_COUNT = 3`
- `HBPROBE_LA_USB_AGGREGATE_WAIT_TICKS = 2 ms`

This reduced 5 MHz USB IN transfer count from about 1790/s to about 700/s. A 4-block 16 KB aggregate configuration was tested but left too little internal RAM for LA start on this board. Raw ring depth was therefore kept at 8 blocks.

## Mode Preservation

PARLIO no-gap mode remains unchanged:

- `on_partial_receive = hbprobe_la_parlio_partial_cb`
- `partial_rx_en = true`
- `indirect_mount = true`
- No `on_receive_done` conversion.
- No `receive_from_isr()` rearm path.

USB aggregate buffers remain `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`.

## Build

- Command: `idf.py build`
- Result: passed.
- Firmware size: `hbprobe.bin` `0xafec0`, app partition free `0x50140`.

## Test Results

Hardware:

- ESP32-P4 board over HS USB.
- Pattern generated on GPIO26..29.
- Command shape: `hbprobe_bulk.py la-capture-pattern --seconds 1 --pattern-mode alt-5a --pattern-frequency-hz 10000 -s 32768 --timeout-ms 2000 --quiet`

### Before/After

| Rate | Build | rx_overflow | comp_overflow | usb_overflow | RLE attempts | RAW frames | RLE frames | raw_path_avg_us | Notes |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 1 MHz | before `6c3141e` | 0 | 0 | 0 | 0 | 978 | 0 | 90 | RAW by old 2 MHz rule |
| 1 MHz | after | 0 | 0 | 0 | 0 | 982 | 0 | 88 | RAW by bandwidth rule |
| 2 MHz | before `6c3141e` | 0 | 0 | 0 | 0 | 1957 | 0 | 90 | RAW by old 2 MHz rule |
| 2 MHz | after | 0 | 0 | 0 | 0 | 1956 | 0 | 99 | RAW by bandwidth rule |
| 5 MHz | before | 1 | 8 | 0 | 139 | 4743 | 139 | 100 | RLE trial caused queue pressure |
| 5 MHz | after, first run | 1 | 0 | 0 | 0 | 4892 | 0 | 89 | comp overflow fixed, one startup rx overflow |
| 5 MHz | after, repeat | 0 | 0 | 0 | 0 | 4891 | 0 | 89 | passed |
| 10 MHz | after optional | 1354 | 2329 | 0 | 0 | 6108 | 0 | 131 | RAW forced but current pipeline cannot sustain full 16ch 10 MHz |

### 5 MHz Passing Run

- `estimated_raw_bytes_per_sec=10000000`
- `auto_raw_safe_limit_bytes_per_sec=20971520`
- `comp_auto_raw_bandwidth_forced_count=4891`
- `comp_rle_attempt_count=0`
- `comp_rle_early_abort_count=0`
- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=18/32`
- `usb_aggregate_max_frames=7`
- `usb_aggregate_avg_frames=6`
- PC observed throughput: about 11.17 MB/s

## 10 MHz Observation

The configured RAW-safe threshold makes 10 MHz 16-channel mode select RAW because the payload estimate is 20,000,000 B/s, below 20 MiB/s. In practice, the existing frame overhead and task/USB path only delivered about 13.9 MB/s to the PC in this test, so 10 MHz overflowed heavily.

This means the next RAW-safe rule should consider either measured USB throughput, frame overhead, or a lower board-specific safe limit. It should not reintroduce RLE trial at rates that are known to be RAW-safe, but 10 MHz full-width capture is not yet safe on the current software path.

## Remaining Bottleneck

5 MHz is now clean after removing RLE trial and increasing USB aggregate size. Above that, the bottleneck is no longer RLE CPU cost; it is the remaining copy/queue architecture:

- PARLIO ISR still copies each partial block into a finite raw ring.
- Encoded frames still traverse comp/sync/USB queues.
- RAW frames include per-frame/channel headers, so wire bandwidth is higher than payload estimate.

Recommended next patch:

- Add a measured/overhead-aware RAW-safe threshold.
- Profile 10 MHz with shorter captures and no status read at start to separate startup transient from steady-state overload.
- Then consider PARLIO DMA block reference rotation or zero-copy staging, but only as a separate patch because it touches the no-gap capture mechanism.
