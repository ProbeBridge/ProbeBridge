# LA PRLE Priority and Channel-Major Feasibility - 2026-06-15

## Base

- Base commit before this task: `7822913 la: add parlio rle psram overflow benchmark`
- Scope: benchmark/direct PRLE path only, plus one benchmark-only word-RLE path.
- Normal LA streaming protocol, USB aggregation, BitScrambler program, and RAW/RLE/AUTO policy were not intentionally changed.

## Hot Path Placement

- Current PRLE hot encoder uses `HBPROBE_LA_PRLE_HOT_ATTR`, defined as `IRAM_ATTR __attribute__((optimize("O3")))`.
- Confirmed hot symbols are linked into IRAM (`0x4ff0...`), including:
  - `hbprobe_la_prle_pair_encode_range`
  - `hbprobe_la_word_rle_put_u64_run`
  - `hbprobe_la_varint_put`
  - `hbprobe_la_put_u32/u64`
  - `hbprobe_la_parlio_partial_cb`
- `hbprobe_la_prle_pair_worker` remains in flash/IROM. This is intentional because it is only the task wait/notify shell; the encode loop it calls is in IRAM.
- SPM/HP core RAM is not used for this dual-core encoder. A previous SPM trial made 40MHz PRLE worse (`encode_avg_us` around 934 us), likely due to contention/placement effects. Current `idf.py size` reports HP core RAM use is only 178 bytes, leaving about 8014 bytes free.

## Task Priority Change

Before this patch:

- PRLE encode task: priority 9
- PRLE pair workers: priority 9
- TinyUSB task: priority 10

That meant the PRLE encoder could not preempt TinyUSB and other higher-priority activity.

After this patch:

- `HBPROBE_LA_PRLE_STOP_TASK_PRIORITY = 14`
- `HBPROBE_LA_PRLE_PAIR_TASK_PRIORITY = 13`
- `HBPROBE_LA_PRLE_ENCODE_TASK_PRIORITY = 12`

This lets the bounded-capture stop task preempt the pair workers, and lets pair workers preempt non-critical USB/bulk/CDC/normal LA tasks while direct PRLE capture is running.

## 40MHz Direct PRLE Result

Command shape:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --payload-bytes 196608 \
  --psram-buffer-bytes 4194304
```

| Test | Target | Payload | Blocks | raw_overflow | overwrite_risk | encode_overflow | queue high | encode avg/max | total avg/max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Before priority change | 4 MB | 192 KB | 122 | 8 | 8 | 0 | 6 | 283/828 us | 290/847 us |
| After priority change | 4 MB | 192 KB | 122 | 0 | 0 | 0 | 2 | 283/918 us | 289/924 us |
| After priority change | 8 MB | 192 KB | 244 | 0 | 0 | 0 | 2 | 271/905 us | 278/954 us |

Conclusion: the 2-channel pair/u64 direct PRLE path is now stable for the tested 40MHz x 16ch bounded capture. The improvement came from eliminating scheduler starvation/queue tail latency, not from making the core RLE loop faster.

## Channel-Major Feasibility

Test conditions:

- Synthetic SPI-dense pattern
- `sample_rate_hz=40MHz`
- `spi_clock_hz=10MHz`
- `spi_burst_bytes=32`
- `spi_gap_bits=8`
- 16 active channels
- 32KB raw block unless noted
- 64-bit RLE word size

| Path | Meaning | Block | Avg/max | 40MHz block window | Margin |
| --- | --- | ---: | ---: | ---: | ---: |
| `pair-word-direct-dual-entropy` | Current-style 2ch pair u64 RLE, no channel-major split | 32KB | 208/220 us | 410 us | 1.97x |
| `group-word-direct-dual-entropy` | Per-channel u64 RLE directly from 16ch/4s layout, no materialized channel-major buffer | 32KB | 339/361 us | 410 us | 1.21x |
| `cpu-channel-major-pack` | CPU physically packs channel-major, then channel-major u64 RLE | 32KB | 1092/1129 us | 410 us | 0.375x |
| `dma2d-pair-gather` | DMA2D pair gather + CPU channel-major build + RLE | 16KB | 2530/2539 us | 205 us | 0.081x |

For `cpu-channel-major-pack`, the split was:

- CPU pack channel-major: 713/734 us
- RLE scan only: 378/395 us

Conclusion:

- Physically converting 16ch/4s data to full channel-major before RLE is not viable for 40MHz real-time compression on the current pipeline.
- Direct per-channel scanning from the 16ch/4s layout may be viable but has much less timing margin than pair-u64 RLE.
- The best production direction remains direct pair-u64 RLE for the fast path, with a later mixed raw/RLE format for high-entropy lanes.

## Memory Impact

Current build:

- `hbprobe.bin`: `0x90790`, 44% app partition free.
- DIRAM used: 475274 bytes, 101190 bytes remain.
- HP core RAM/SPM used: 178 bytes, 8014 bytes remain.
- Direct PRLE static internal payload: 192KB.
- Runtime direct PRLE status after test:
  - internal free/largest: 156408 / 90112 bytes
  - PSRAM free/largest: 33462724 / 33030144 bytes

## Normal 5MHz Streaming Regression

One 5MHz streaming run immediately after benchmark work showed intermittent queue pressure:

- `rx_overflow=3`
- `comp_overflow=28`
- `usb_overflow=0`
- raw/comp queue high watermark reached 8/32

Two immediate retries were clean:

| Retry | rx_overflow | comp_overflow | usb_overflow | raw high | comp high | raw pack avg/max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Retry 1 | 0 | 0 | 0 | 3 | 6 | 67/503 us |
| Retry 2 | 0 | 0 | 0 | 3 | 5 | 67/702 us |

This means normal streaming was not intentionally broken, but it still has an existing intermittent RAW-pack/queue long-tail risk.

## Build and Flash

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: passed
- `idf.py build`: passed
- Flash to `/dev/cu.usbmodem11101`: passed

## Recommendation

1. Keep the priority change for direct PRLE benchmark and future production direct PRLE capture.
2. Keep SPM unused for this dual-core pair-RLE loop unless a very small single-core kernel is isolated and re-tested.
3. Do not pursue full physical channel-major conversion as the 40MHz production path.
4. Next production step: write the direct pair-u64 mixed raw/RLE frame into the PSRAM segment ring with per-segment cache-sync state, then feed LA EP IN from already-synced segments.
5. Separately investigate normal 5MHz streaming long-tail queue pressure; it is not caused by USB overflow.
