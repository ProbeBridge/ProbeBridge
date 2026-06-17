# LA PRLE Block-Level Dual-Core Benchmark - 2026-06-18

## Base

- Base commit: `9c28bc6 la: add prle frame assembly ab benchmark`
- Goal: add a benchmark-only `direct-internal-block` PRLE path that reuses the existing internal DMA raw blocks and PSRAM block ring, without allocating another large internal benchmark buffer.
- Scope: benchmark only. Normal LA streaming, RAW/RLE/AUTO policy, BitScrambler program, USB aggregation protocol, and host LA frame protocol are not replaced.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

- Added PRLE mode `direct-internal-block`.
- PARLIO/BitScrambler still writes into the existing internal direct payload blocks:
  - raw block size: `32320 B`
  - raw block count: `6`
  - total direct payload: `193920 B`
- ISR queues each completed raw block to a shared completed-block queue.
- Two benchmark workers are created and pinned across CPU cores. Each worker consumes a whole raw block, encodes one PRLE frame directly into a PSRAM block payload, syncs that PSRAM block, and marks the block ready.
- The block path bypasses the previous pair-mode compact/staging/writer path.
- Stop now drains completed block work before terminating workers, so short captures do not drop queued blocks.
- Added status fields for worker split, worker timing, direct PSRAM block timing, allocation failures, and queue high watermark.
- Host `hbprobe_bulk.py` now accepts `--mode direct-internal-block` and prints a `prle-block-workers` summary line.

## Memory Adjustment

With the added PRLE benchmark state, normal LA streaming could fail to start because internal DMA heap was too tight and fragmented. To keep normal LA usable:

- normal LA raw ring count was reduced from `8` to `4`
- normal LA USB aggregate block size was reduced from `16 KB` to `8 KB`
- LA USB aggregate buffers are preallocated before normal capture buffers
- PRLE benchmark start releases normal LA capture buffers first

This is a resource-pressure mitigation, not a final memory plan. The 5 MHz normal streaming regression below passed, but comp queue high watermark still reached `32/32`.

## Build

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`: passed
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: passed
- Firmware flashed successfully with the macOS workflow script.

## Test Results

All PRLE tests used `active_channels=16`, `raw_block_bytes=32320`, `raw_block_count=6`, and PRLE output to PSRAM blocks only. USB LA streaming was not enabled for these PRLE tests.

| Test | Result | Overflow | Queue HWM | Workers | Timing |
| --- | --- | --- | --- | --- | --- |
| block 10 MHz, 256 KiB target | pass | raw=0, encode=0, psram=0 | 1/6 | 0/8 blocks | interval=1616 us, encode avg/max=855/976 us, total avg/max=1087/1303 us |
| block 20 MHz, 512 KiB target | short run pass, no realtime margin | raw=0, encode=0, psram=0 | 3/6 | 11/5 blocks | interval=808 us, encode avg/max=1280/2507 us, total avg/max=1641/3361 us |
| block 40 MHz, 1 MiB target | fail | raw=229, encode=0, psram=0, overwrite risk=229 | 6/6 | 0/8 blocks | interval=404 us, encode avg/max=1912/4109 us, total avg/max=2305/5040 us |
| pair 10 MHz regression | pass | raw=0, encode=0, psram=0 | 1/6 | pair worker enabled | interval=1616 us, encode avg/max=1071/2249 us, total avg/max=1160/2313 us |
| normal LA 5 MHz streaming | pass | rx=0, comp=0, usb=0 | raw=3/4, comp=32/32 | n/a | raw path avg/max=82/279 us, PC throughput=11.30 MB/s |

Raw logs are under `capture/prle_block_worker_20260618/`.

## Interpretation

`direct-internal-block` verifies that whole-block PRLE encode can be benchmarked without extra large internal buffers and without the previous PSRAM writer task. It is useful as an A/B path.

It is not yet a 16ch 40 MHz product path:

- At 40 MHz, the raw block interval is about `404 us`; measured block total time is about `2305 us` average.
- The 40 MHz run fills the 6-block raw queue and reports `raw_overflow=229`.
- Worker participation is inconsistent. Final 10 MHz and 40 MHz runs were consumed only by worker1; 20 MHz happened to split work 11/5. This points to scheduler/core-affinity/ISR load issues before considering algorithmic speed alone.
- Even when 20 MHz has no overflow in this short target test, total block time is about `2.03x` the realtime block interval, so it is not continuous-safe.

The existing `direct-internal-pair` path remains the better product candidate for now. It has better integration with the current dual-core pair worker model and continues to pass 10 MHz in this regression run.

## Next Recommendation

Do not make block-level direct-to-PSRAM the default 40 MHz encoder path yet.

Next work should focus on the current product path:

1. Make encoder core placement explicit and prove both HP cores actually consume work at high ISR load.
2. Keep `2ch-pair u64 RLE` and direct-from-16ch/4s layout as the primary realtime PRLE candidate.
3. Reduce or eliminate per-block cache sync/PSRAM sync from the realtime critical section where possible.
4. Keep bounded raw-buffer capture as the fallback when entropy is high or mixed PRLE cannot stay below the realtime budget.
5. Revisit internal RAM partitioning separately; normal 5 MHz now passes but the queue high watermark shows the memory margin is still tight.

