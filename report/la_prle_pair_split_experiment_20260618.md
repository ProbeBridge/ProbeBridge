# LA PRLE pair-split and queue experiments - 2026-06-18

## Goal

Continue moving the 16-channel 40 MHz LA backend toward sustained no-overflow capture.
The tested path was:

`PARLIO/GDMA raw block -> internal PRLE encode -> DMA2D internal-to-PSRAM -> fake USB consume`

This round focused on reducing encode tail latency after the previous DMA2D backend work.

## Final code state

- `HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT` is present but defaults to `0`.
- `HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE` is present but defaults to `0`.
- Runtime default remains the previous two block workers, separate queues, direct sequential PRLE frame encoder.
- Internal staging remains 3 blocks. The 4-stage test was reverted because it increased memory pressure and made performance much worse.
- The board was flashed with the final default-off build.

## Validation commands

Build/flash:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py build
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Pattern source:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
```

Benchmark:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 40000000 --active-channels 16 --seconds 2 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2 --timeout-ms 10000 --quiet
```

Logs are in:

`capture/la_pair_split_20260618/`

## Results

| Variant | Default | Result | Key data |
|---|---:|---:|---|
| single block pair-split, contiguous 0..3 / 4..7 | no | fail | `raw_overflow=257`, `total_avg/max=345/3282us`, `pair_wait_max=2839us` |
| pair-split, even/odd pair stride | no | fail | `raw_overflow=480`, `total_avg/max=362/4303us`, `pair_wait_max=3904us` |
| pair-split, core affinity swapped | no | fail | `raw_overflow=604`, `total_avg/max=346/4232us`, `local_max=4139us` |
| restored default 3-stage, two separate queues | yes | fail in repeated 2s runs | `raw_overflow=218..395`, `stage_acq_fail=1`, `stage_acq_max=2917..3462us` |
| 4 internal stages | no | severe fail | `raw_overflow=44586`, `encode_avg=2860us`, internal free fell to about `42KB` |
| shared ready queue | no | fail | `raw_overflow=954`, worker split `2711/2238`, `stage_acq_fail=1`, `writer_max=3986us` |

## Findings

The per-block dual-core pair-split reduced average encode time in one variant, but it introduced FreeRTOS task-notification/join tail latency. The worst `pair_wait` reached milliseconds, which is too large for a 40 MHz block interval of about `404us`.

The 4-stage test removed some stage scarcity in theory, but the extra internal buffer consumed too much internal RAM and increased cache/memory pressure. It caused a much larger collapse than the original 3-stage path.

The shared ready queue balanced block counts better, but did not solve the real long tail. When DMA2D writer or stage acquisition stalls for several milliseconds, both workers eventually block behind unavailable stages.

The current bottleneck is no longer simple average encode throughput. It is tail latency around output-stage availability and task scheduling. A design that waits inside a worker for a free stage cannot guarantee 40 MHz continuous capture with only a few internal buffers.

## Next steps

1. Do not pursue per-block FreeRTOS notify/join pair-split as the main hot path.
2. Add marker timing around stage acquire, DMA2D submit/done, and worker encode entry/exit to verify whether stalls align with writer DMA or scheduler pauses.
3. Replace the blocking stage acquisition in encode workers with a nonblocking pipeline design:
   - fixed per-worker output scratch or job slots,
   - a writer-owned queue,
   - no worker waiting on `xQueueReceive(..., 3ms)` in the hot path.
4. If dual-core pair-split is retried, use persistent polling workers and multiple outstanding block job descriptors, not one FreeRTOS notify/join per block.
5. Re-evaluate raw block size after the writer path is nonblocking; smaller blocks may reduce encode tail but will increase scheduling overhead, so this should be tested only with markers.

