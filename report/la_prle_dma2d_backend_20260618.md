# LA PRLE DMA2D backend optimization - 2026-06-18

## Goal

Optimize the HB LA backend path for:

`PARLIO/GDMA raw block -> internal PRLE encode -> DMA2D internal-to-PSRAM -> fake USB stream consume`

The practical target in this round was sustaining the existing 16-channel 40 MHz PARLIO input benchmark while keeping the encoded output path off the PSRAM CPU-write hot path.

## Code changes

- Direct-internal-block mode now allocates the raw PARLIO ring from internal DMA-capable RAM instead of PSRAM.
- Direct block workers are split onto two per-worker queues; ISR routes completed raw blocks by block sequence parity.
- Encode output goes into internal staging buffers, then a PSRAM writer task copies complete PRLE blocks to PSRAM with DMA2D.
- The PSRAM writer no longer performs per-block `esp_cache_msync(... DIR_C2M)` after DMA2D writes. The PSRAM ring is invalidated once at start with `DIR_M2C`.
- DMA2D M2M copy now reuses a preallocated transaction object and semaphore for PRLE copies; this removes per-block heap allocation and semaphore creation.
- The direct PRLE wrapper and small header helpers were moved into the IRAM/O3 hot path.
- Pair-level profiling counters are disabled in block-worker mode to avoid cross-core cacheline contention in the encode hot path.
- Current memory tradeoff: 4 raw blocks, 3 staging blocks, 32 KB PRLE frame capacity.

## Validation

Build:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py build
```

Flash:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Pattern source:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
```

Benchmark command:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 40000000 --active-channels 16 --seconds 2 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2 --timeout-ms 10000 --quiet
```

Logs are under `capture/la_prle_dma2d_backend_20260618/`.

## Results

| Test | Result | Notes |
|---|---:|---|
| 30 MHz, 3 raw / 3 stage after stage wait | Fail | `raw_overflow=43`, stage fail fixed but raw ring still shallow. |
| 30 MHz, skip final PSRAM C2M sync | Pass | `raw=0 encode=0 psram=0`, `cache_sync=0/0us`. |
| 40 MHz, reused DMA2D transaction | Near pass | `raw_overflow=3`, `dma2d max` reduced from about 1.1 ms to about 0.54 ms. |
| 40 MHz, IRAM direct encode | Near pass | `raw_overflow=1`, encode max reduced enough to nearly pass 1 s. |
| 40 MHz, pair profile disabled | Pass, 2 s | `raw=0 encode=0 psram=0`, `direct_payload=96960`, 3 raw blocks. |
| 40 MHz, 3 raw / 3 stage, 3 s | Fail | `raw_overflow=299`; long-run margin still too small. |
| 40 MHz, 4 raw / 2 stage, 3 s | Fail | `raw_overflow=422`, `stage_acq_fail=1`; too few stages. |
| 40 MHz, 4 raw / 3 stage / 32 KB frame, 2 s | Pass | `raw=0 encode=0 psram=0`, `direct_payload=129280`. |
| 40 MHz, 4 raw / 3 stage / 32 KB frame, 3 s | Fail | `raw_overflow=62`, `psram_overflow=1`; improved vs 3 raw but not continuous. |

Best current passing result:

- Input: 40 MHz x 16 bit, observed about 73.2 MB/s.
- Duration: 2 s.
- Raw ring: 4 x 32320 B internal DMA RAM.
- Internal staging: 3 x 32832 B.
- Fake USB stream: about 146.9 MB/s completed.
- Errors: `raw=0 encode=0 psram=0 late_cb=0`.

## Current bottleneck

The average path is fast enough, but 40 MHz has inadequate tail latency margin:

- Block interval at 40 MHz x 16 bit is about 404 us.
- Current total worker time averages about 456 us per block, but work is split across two workers, so average throughput is close.
- Long-tail worker time still reaches about 1.18 ms in the passing 2 s run and about 1.74 ms in the failing 3 s run.
- The raw ring can absorb short tails, but not sustained or clustered tails.

The remaining bottleneck is not PSRAM bandwidth. It is per-block PRLE encoding tail latency plus stage acquisition jitter. DMA2D is now mostly a secondary effect.

## Next steps

1. Implement single-block dual-core pair-split encode: one coordinator block, two encode workers each handle 4 channel-pairs, then join and submit one stage.
2. Keep raw ring depth at 4 and stage count at 3; the current 32 KB frame capacity is sufficient for the 32320 B raw block pair-frame fallback.
3. Keep pair-level profiling disabled by default in performance mode; add an explicit profiling mode if detailed counters are needed.
4. After pair-split encode, rerun 40 MHz for 3 s and then longer durations. Current tool cannot run 5 s at 40 MHz through `--seconds` because target bytes exceeds the control encoding limit.
