# LA PRLE RLE Hot Path Optimization

Date: 2026-06-16

Base commit: `8bda68e la: prioritize prle staging allocations`

## Scope

This is the RLE hot path deeper optimization task from `report/la_prle_optimization_task_list_20260616.md`.

Rule followed: stop after this task and wait for human confirmation before starting the next task.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `report/la_prle_optimization_task_list_20260616.md`
- `report/la_prle_rle_hot_path_20260616.md`

## Implementation Kept

The production PRLE 16ch pair-u64 encoder still uses the same frame format and the same pair RLE unit. The kept change only tightens the single-pair hot loop:

- initialize the first gathered u64 word before the loop
- start the loop at word 1
- remove the per-word `run == 0` branch from the hot loop
- replace `raw + word * 64 + pair` with a striding pointer incremented by 64 bytes

Unchanged:

- PARLIO no-gap mode
- BitScrambler program
- PRLE pair frame format
- PSRAM fixed block format
- USB/host protocol
- 192 KB direct internal payload limit
- two 32 KB internal DMA PSRAM staging blocks

## Rejected Experiment

I tested a 4-pair "quartet" encoder that scanned one quartet at a time using eight 32-bit loads and updated four pair RLE states per pass.

That version was rejected and not kept.

Observed 40 MHz / 8 MB result with quartet encoder:

| Field | Result |
|---|---:|
| raw_overflow | 1513 |
| direct_completed/encoded_blocks | 244/244 |
| raw_queue_high_watermark | 6/6 |
| encode_avg/max_us | 411/1062 |
| total_avg/max_us | 413/1065 |

Conclusion: on ESP32-P4 this gather strategy is slower than the byte-lane gather used by the current single-pair encoder.

## Test Results

### 40 MHz, 16ch, direct-internal-pair, 8 MB target

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --target-bytes 8388608 \
  --payload-bytes 196608 \
  --psram-buffer-bytes 4194304 \
  --quiet \
  --timeout-ms 10000
```

| Field | Before | After |
|---|---:|---:|
| raw_overflow | 0 | 0 |
| encode_overflow | 0 | 0 |
| psram_overflow | 0 | 0 |
| direct_completed/encoded_blocks | 256/256 | 256/256 |
| raw_queue_high_watermark | 3/6 | 2/6 |
| dma2d_write_count | 2 | 2 |
| encode_avg_us | 257 | 227 |
| encode_max_us | 740 | 751 |
| total_avg_us | 260 | 230 |
| total_max_us | 743 | 754 |
| psram_block_header_write/error | 2/0 | 2/0 |
| psram_block_frame_split_count | 1 | 1 |

Result: passed.

### 40 MHz, 16ch, direct-internal-pair, 4 MB target

| Field | Result |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_completed/encoded_blocks | 128/128 |
| raw_queue_high_watermark | 2/6 |
| encode_avg/max_us | 229/682 |
| total_avg/max_us | 232/685 |
| psram_block_header_write/error | 1/0 |

Result: passed.

### 5 MHz Normal Streaming Regression

First run repeated the known intermittent normal-streaming issue:

- `rx_overflow=3`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=8/8`

Clean retry:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=16/32`
- PC observed throughput: `11.17 MB/s`

This remains a separate pending task.

## Conclusion

The kept hot-loop change is small but useful. On the 40 MHz / 8 MB PRLE path, average encode time improved from about 257 us to about 227 us per 32 KB raw block, while preserving the existing frame format and clean overflow counters.

The failed quartet scan is important: reducing pass count is not automatically faster on this CPU because the 32-bit gather/shuffle version increases ALU work and queue pressure. The next RLE work should stay close to the proven single-pair byte-lane gather unless a new benchmark proves otherwise.

## Next Task

Wait for human confirmation before starting:

1. Restore or optimize PRLE fixed block size.
