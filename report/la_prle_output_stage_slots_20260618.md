# LA PRLE output-stage slot experiment - 2026-06-18

## Goal

Reduce 40 MHz LA backend overflows by decoupling encode workers from DMA2D/PSRAM writer tail latency.

The tested path remains:

`PARLIO/GDMA -> internal raw ring -> internal PRLE encode -> internal output stage -> DMA2D to PSRAM -> fake USB consume`

No raw data is encoded from PSRAM. The ambiguous internal `psram_stage` naming was renamed to `output_stage` to reflect that these buffers are internal RAM output slots waiting for the writer.

## Code changes

- Renamed internal staging fields/types from `psram_stage*` to `output_stage*`.
- Added separate stage-count constants:
  - legacy path: `HBPROBE_LA_PRLE_PSRAM_LEGACY_STAGING_BLOCK_COUNT=4`
  - block-worker path: `HBPROBE_LA_PRLE_PSRAM_BLOCK_STAGING_BLOCK_COUNT=9`
- Kept compact block-worker output stage size at `16KB`.
- Changed direct block-worker output-stage acquisition to nonblocking:
  - old: `xQueueReceive(..., pdMS_TO_TICKS(3))`
  - new: `xQueueReceive(..., 0)`

This is a first slot-ring prototype. It does not yet fully move PSRAM block allocation into the writer, but it removes millisecond blocking waits from the worker hot path when slots are available.

## Validation commands

Build/flash:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py build
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

Pattern:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-stop
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
```

Benchmark:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 40000000 --active-channels 16 --seconds 2 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2 --timeout-ms 10000 --quiet
```

Logs:

- `capture/la_stage8_nonblock_20260618/`
- `capture/la_stage9_nonblock_20260618/`
- `capture/la_stage9_nonblock_fresh3s_20260618/`
- `capture/la_output_stage9_nonblock_final2s_20260618/`
- `capture/la_output_stage10_nonblock_20260618/`

## Results

| Variant | Duration | Result | Key data |
|---|---:|---|---|
| compact 4-slot baseline | 2s | fail | `raw_overflow=485`, `psram_overflow=1`, `stage_acq_max=2595us`, internal `140964/73728` |
| 8 output slots, nonblocking | 2s | much improved but fail | `raw_overflow=25`, `psram_overflow=4`, `stage_acq_fail=4`, internal `75252/31744` |
| 9 output slots, nonblocking | 2s | pass | `raw/encode/psram_overflow=0`, `stage_acq_fail=0`, internal `58792/27648` |
| 9 output slots, nonblocking | 3s | pass once | `raw/encode/psram_overflow=0`, `stage_acq_fail=0`, `writer_max=1630us` |
| 9 output slots, nonblocking | 3s | fail once | `raw_overflow=40`, `psram_overflow=3`, `stage_acq_fail=3`, `encode_max=4438us` |
| 10 output slots, nonblocking | 3s | severe fail | `raw_overflow=66878`, internal `42396/16384`, encode avg/max `2794/8532us` |

Final flashed 9-slot 2s smoke:

- Observed raw input: `73.033 MB/s`
- Encoded raw throughput: `72.905 MB/s`
- Compressed written throughput: `18.589 MB/s`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `hot_stage_acquire_avg/max=1/29us`
- `hot_stage_acquire_fail_count=0`
- worker0 total avg/max `486/623us`
- worker1 total avg/max `643/1154us`
- internal free/largest `58792/27648`

## Findings

The hypothesis was correct: increasing internal output slots and making acquisition nonblocking removed the previous millisecond stage-acquire wait from the worker hot path. The 4-slot baseline had millisecond stage-acquire tails; 9-slot runs show stage acquire in tens of microseconds or less.

9 output slots is the current best point. It can pass 40 MHz for 2 seconds and passed one fresh 3-second run. However, one 3-second run still failed with a rare encode tail (`encode_max=4438us`), so this is not yet a guaranteed long-run solution.

10 output slots is worse, not better. The extra 16KB internal slot drops the largest internal free block to `16384` bytes and causes severe encode/msync slowdown. Internal RAM pressure is now a hard constraint.

The remaining bottleneck is encode tail variance and internal RAM pressure, not average PSRAM bandwidth. The writer average remains small, but rare long encode or writer tails can still exhaust the small raw ring.

## Next steps

1. Keep 9 output slots as the current default.
2. Do not increase slot count further without freeing internal RAM elsewhere.
3. Profile why worker0/worker1 encode tails occasionally jump to milliseconds.
4. Move from shared output-stage pool to per-worker scratch slots plus writer-owned PSRAM block allocation, so worker timing is less coupled to PSRAM block state.
5. Add a high-entropy fallback plan, because 16KB compact output slots are valid for the current counter8clk pattern but not guaranteed for arbitrary LA data.
