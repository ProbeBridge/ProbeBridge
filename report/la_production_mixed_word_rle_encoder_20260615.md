# LA production mixed word-RLE encoder report

Date: 2026-06-15
Base commit: `d8cee0a la: benchmark realtime 16ch word rle`

## Scope

This change turns the previous dual-core entropy-selected 16ch word-RLE scanner into a production encoder path. It writes mixed per-channel RAW / WORD_RLE frames into the existing LA compressed block path, then the existing PSRAM/cache-sync/USB aggregation path handles delivery.

Normal AUTO/RAW streaming behavior is preserved. The new path is selected by forcing RLE policy from the host; reset restores AUTO.

Changed files:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Production encoder

The existing per-channel LA frame container is reused. A new per-channel encoding value is added:

- `encoding=0`: RAW
- `encoding=1`: legacy bit-level RLE
- `encoding=2`: WORD_RLE

For WORD_RLE, channel header byte `aux` is set to `8`, meaning the RLE unit is a 64-bit word. Payload records are:

```text
u64 little-endian logical_word
varint run_count
```

Each channel can independently be encoded as RAW or WORD_RLE in the same frame. The entropy selector samples each channel and picks WORD_RLE only when the estimated run count is useful. Channels with high activity remain RAW.

The current production fast path is specialized for the P4 16ch / 4-sample group-major BitScrambler output. It directly splits two channel bits into per-channel 64-bit logical words and performs RLE on those words. It does not bit-expand the RLE unit.

Small or non-128-byte-aligned partial blocks use the existing RAW fast path instead of falling back to the slow legacy bit-RLE path. This avoids the first partial block causing a large latency spike.

## Control and status

New vendor request:

- `HBPROBE_REQ_LA_COMP_POLICY = 0x57`

Host option:

```bash
hbprobe_bulk.py la-capture --comp-policy auto|raw|rle ...
```

Status fields added:

- `word_rle_frame_count`
- `word_rle_last_rle_mask`
- `word_rle_last_raw_mask`
- `word_rle_fallback_count`
- `word_rle_worker_timeout_count`
- `word_rle_slot_bytes`

The top-level USB control dispatcher now forwards the new request to the LA handler. Without this, the host saw a STALL/Pipe error when setting compression policy.

## Worker lifecycle

The production WORD_RLE encoder uses two worker tasks to split channel-pair work across cores. They are not created permanently at boot because internal RAM is tight. They are created only for forced RLE capture and are destroyed on stop/reset.

This avoids the earlier `ESP_ERR_NO_MEM` failure when starting normal LA capture after reserving worker stacks.

Dynamic code loading was not implemented. The current safe implementation uses static specialized C paths. If more speed is needed, the next reasonable step is additional static specializations by active channel mask or protocol class, not runtime-generated IRAM code.

## Hardware tests

Build result:

- `idf.py build`: pass
- flashed to ESP32-P4 over `/dev/cu.usbmodem11101`

### 5 MHz AUTO streaming

AUTO remains RAW-forced at this rate.

| Run | rx_overflow | comp_overflow | usb_overflow | Notes |
| --- | ---: | ---: | ---: | --- |
| first run after reset | about 6 | 0 | 0 | intermittent startup pressure, raw ring briefly reaches 8/8 |
| warm retry | 0 | 0 | 0 | clean |

Clean retry highlights:

- `raw_path_avg_us`: about 84 us
- `raw_direct_pack_avg_us`: about 67 us
- `raw_ring_high_watermark`: 5/8
- `comp_ring_high_watermark`: 9-10/32
- PC throughput: about 11.17 MB/s

### 5 MHz forced RLE streaming

| Run | rx_overflow | comp_overflow | usb_overflow | Notes |
| --- | ---: | ---: | ---: | --- |
| first run after reset | about 7 | 0 | 0 | same startup pressure pattern |
| warm retry | 0 | 0 | 0 | clean |

Clean forced-RLE retry highlights:

- `comp_raw_frame_count`: 1
- `comp_rle_frame_count`: 1474
- `word_rle_frame_count`: 1474
- `word_rle_last_rle_mask`: `0xffff`
- `word_rle_last_raw_mask`: `0x0000`
- `word_rle_slot_bytes`: 208
- `rle_path_avg_us`: about 106 us
- `rle_path_max_us`: about 720 us
- compression ratio: about 4.91x
- PC throughput: about 2.04 MB/s

The single RAW frame is the non-aligned first partial block using the intended RAW fallback.

### Synthetic 40 MHz SPI-density benchmark

Command used:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --word-path group-word-direct-dual-entropy \
  --rle-layout 16x4 \
  --word-bits 64 \
  --word-buffer-bytes 32768 \
  --word-iterations 5 \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --spi-clock-hz 10000000 \
  --spi-burst-bytes 64 \
  --spi-gap-bits 8 \
  --timeout-ms 30000
```

Result:

- `last_error=0`
- `transform_match=1`
- `scan_avg_us=336`
- `scan_max_us=360`
- 32 KiB block interval at 40 MHz x 16ch: about 410 us
- realtime margin: about 1.22x
- scan throughput: about 97.3 MB/s
- `rle_channel_mask=0x3333`
- `raw_channel_mask=0xcccc`
- compression ratio: about 1.87x

This shows the static dual-core word-RLE arithmetic can be fast enough on 32 KiB internal chunks for the SPI-density synthetic case. It does not prove the current 2 KiB partial streaming pipeline can sustain 40 MHz continuously.

## PPA / DMA2D check

PPA was inspected as a possible hardware reorder engine. The available operations are image SRM, blend, and fill. They operate on pixels/rows and do not provide the needed 4-bit nibble split/gather from 16ch/4-sample group-major into per-channel word lanes. PPA could potentially move whole byte lanes, but it still leaves the critical nibble split and per-channel packing to the CPU.

DMA2D benchmark results:

| Path | Buffer | Result |
| --- | ---: | --- |
| `dma2d-pair-gather` | 16 KiB | correct but slow: `copy_avg_us=2343`, `scan_avg_us=2535`, about 6.46 MB/s |
| `dma2d-4bpp-gather` | 4 KiB | timed out with `ESP_ERR_TIMEOUT` |

DMA2D is therefore not useful for this realtime 16ch reorder path as currently available through the driver/register path tested here. The CPU specialized direct split remains much faster.

## Remaining bottlenecks

This patch implements the production mixed frame encoder, but it does not make 40 MHz continuous USB streaming work. The remaining streaming bottlenecks are still outside the word-RLE arithmetic:

- PARLIO partial callbacks are still about 2048 bytes.
- Normal streaming still copies partial data into the raw ring.
- Encode is still scheduled per partial block.
- Queue pressure appears during startup and at high rates.
- USB overflow remains 0 in the known failing 40 MHz normal streaming case, so the front-end and USB are not the first bottleneck.

Recommended next patches:

1. Increase production raw/encode block granularity, or use direct internal DMA ownership, so the encoder sees larger chunks.
2. Add startup prewarm or delayed immediate status/read behavior to reduce first-run queue pressure.
3. Keep the direct PSRAM raw-buffer capture path as the high-rate bounded-capture product path until continuous 40 MHz streaming has a larger-node pipeline.
4. Avoid dynamic code loading for now; use static channel-mask/protocol specializations if profiling shows branch overhead is still material after block size is fixed.
