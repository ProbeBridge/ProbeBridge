# LA PRLE Pair Worker Batching

Date: 2026-06-16

Base commit: `a3196ed la: add async prle psram writer`

## Scope

This is task 1 from `report/la_prle_optimization_task_list_20260616.md`.

Rule followed: stop after this task and wait for human confirmation before starting the next task.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `report/la_prle_optimization_task_list_20260616.md`
- `report/la_prle_pair_worker_batching_20260616.md`

## Implementation

Previous PRLE pair encoder created two workers:

- `la_prle0` pinned to core0
- `la_prle1` pinned to core1

The encode task itself is pinned to core1, so `la_prle1` added same-core wake/wait overhead. This patch keeps only the remote core0 worker and lets the encode task process the second pair range locally.

Current split:

- core0 worker: pair range `[0, (active_pairs + 1) / 2)`
- encode task on core1: pair range `[(active_pairs + 1) / 2, active_pairs)`

Unchanged:

- PARLIO no-gap mode
- BitScrambler program
- PRLE frame format
- PSRAM fixed block format
- USB/host protocol
- RLE word format

## Build And Flash

- `idf.py build`: passed
- `idf.py -p /dev/cu.usbmodem11101 flash`: passed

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

| Field | Baseline at `a3196ed` | After this patch |
|---|---:|---:|
| raw_overflow | 0 | 0 |
| encode_overflow | 0 | 0 |
| psram_overflow | 0 | 0 |
| raw_queue_high_watermark | 3/6 | 2/6 |
| direct_completed/encoded_blocks | 256/256 | 256/256 |
| frame_count | 256 | 256 |
| dma2d_write_count | 2 | 2 |
| encode_avg_us | 274 | 256 |
| encode_max_us | 897 | 709 |
| total_avg_us | 280 | 260 |
| total_max_us | 904 | 828 |
| psram_block_finalized_count | 2 | 2 |
| psram_block_header_write/error | 2/0 | 2/0 |
| psram_block_frame_split_count | 1 | 1 |

Result: passed. The local/remote split reduced fixed scheduling overhead and lowered queue pressure without changing data format.

### 40 MHz, 16ch, direct-internal-pair, 4 MB target

| Field | Result |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| raw_queue_high_watermark | 3/6 |
| direct_completed/encoded_blocks | 128/128 |
| encode_avg/max_us | 263/712 |
| total_avg/max_us | 266/736 |
| psram_block_header_write/error | 1/0 |

Result: passed.

### 5 MHz normal streaming regression

First run showed the known intermittent normal streaming issue:

- `rx_overflow=3`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=8/8`

Clean retry:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=15/32`
- PC observed throughput: `11.17 MB/s`

This issue remains on the task list as a separate normal-streaming investigation. The PRLE product path did not regress.

## Conclusion

The first worker-batching step is successful. It removes the same-core `la_prle1` handoff and keeps one remote worker plus local encode-task processing. 40 MHz 16ch PRLE direct-internal-pair remains clean at 4 MB and 8 MB targets, with slightly better average and max encode timing.

## Next Task

Wait for human confirmation before starting:

1. Expand direct internal payload blocks.
