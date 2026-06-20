# LA PRLE Dual Worker PSRAM Ring Report

Date: 2026-06-20

## Goal

Replace the abandoned shared-tail/pump PRLE output experiment with a simpler product path:

- two encoder workers each own one half of the PSRAM block ring;
- each worker maintains its own write cursor and free count;
- one USB drain task polls both worker-owned rings;
- keep RLE/RAW/BitScrambler/encoder algorithms unchanged.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

No host protocol, BitScrambler, RLE encoder, RAW pack, or compression policy changes were made.

## Implementation

The fixed PSRAM block ring is split at PRLE start:

- worker 0 owns the first half of `psram_block_count`;
- worker 1 owns the second half;
- odd block counts give the extra block to worker 0;
- worker-local metadata tracks `block_start`, `block_count`, `write_index`, and `free_count`.

The product DMA2D path now allocates output blocks through:

- `hbprobe_la_prle_acquire_direct_output_block_for_worker_sequence()`

This function only scans the owning worker's block range. A full worker half requests the existing bounded stop path instead of borrowing from the other half.

The USB path still uses one task:

- `hbprobe_la_prle_usb_stream_task()`
- `hbprobe_la_prle_usb_stream_submit_next()`

`submit_next()` now round-robin scans the two worker-owned rings and submits any READY block to the configured LA IN endpoint slots. PC-side ordering remains sequence based.

Block release paths now update both global and worker-local free counts through:

- `hbprobe_la_prle_note_block_alloc_locked()`
- `hbprobe_la_prle_note_block_free_locked()`

## Build

Command:

```bash
. /Users/franklong/esp/esp-idf/export.sh >/tmp/hbprobe_idf_export.log && idf.py build
```

Result: pass.

Firmware was flashed to the local HBProbe P4 board through the macOS workflow helper.

## Tests

Testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

### 40MHz / 7ch / 0.2s

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 0.2 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --async-depth 8 --timeout-ms 20000 --quiet
```

Result: pass.

Key counters:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `usb_stream_stale_complete_count=0`
- `prle_seq_ready/submit/complete missing=0 error=0 duplicate=0`
- worker blocks: `248 / 248`
- worker queue high watermark: `2 / 2`
- observed input rate: `78.32 MB/s`
- encoded raw rate: `76.75 MB/s`
- written payload rate: `20.20 MB/s`

### 40MHz / 7ch / 1s

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 1 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --async-depth 8 --timeout-ms 40000 --quiet
```

Result: clean bounded stop, not a 1s continuous capture.

Key counters:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `usb_stream_stale_complete_count=0`
- `prle_seq_ready/submit/complete missing=0 error=0 duplicate=0`
- worker blocks: `366 / 365`
- worker queue high watermark: `2 / 2`
- `psram_full_stop_requested=1`
- `psram_full_stop_reason=1`
- capture elapsed: about `303 ms`

First failure reason:

The run stops early because the current PRLE block storage is still effectively one encoded frame per 65024B PSRAM block. At 40MHz/7ch the average frame payload is about 8.5KB, so each 65KB block wastes most of its capacity. The PSRAM block count is exhausted before the requested 1s window even though encoder and DMA2D correctness counters are clean.

This is not evidence that the encoder is too slow. The worker queues stay shallow and overflow counters remain zero.

### 5MHz Normal Product Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 1 --timeout-ms 20000 --quiet
```

Result: pass.

Key counters:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `usb_stream_stale_complete_count=0`
- worker blocks: `155 / 155`
- worker queue high watermark: `1 / 1`
- `psram_full_stop_requested=0`

## Conclusion

The two-worker/two-half PSRAM ring removes the shared-tail contention path and works for 40MHz/7ch short captures. The remaining 1s limitation is the fixed 65KB block granularity with one encoded frame per block, plus small USB submissions, not RLE/BitScrambler/encoder throughput.

## Recommended Next Step

Keep the two-worker ownership model, but replace `1 frame -> 1 PSRAM block` with a byte/record ring inside each worker half:

- workers append multiple encoded frames into their own PSRAM half;
- publish larger USB-visible spans, preferably near the high-throughput LA EP transfer size;
- keep a single USB drain task polling both halves;
- PC continues to reorder by frame/block sequence.

This should improve both PSRAM depth utilization and USB drain throughput without returning to shared-tail races.
