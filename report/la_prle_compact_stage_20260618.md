# LA PRLE compact staging experiment - 2026-06-18

## Goal

Continue optimizing the 16-channel LA backend path:

`PARLIO/GDMA raw block -> internal PRLE encode -> DMA2D internal-to-PSRAM -> fake USB consume`

This round tested whether smaller internal PSRAM staging buffers reduce stage-acquire tail latency and internal RAM pressure.

## Code state

- `HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE=1`
- `HBPROBE_LA_PRLE_ZC_COMPACT_STAGE_BYTES=16KB`
- `HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT=4`
- `HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE=0`
- `HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT=0`

The final flashed build keeps compact staging enabled and leaves shared queue / pair-split disabled.

## Validation

Build and flash:

```powershell
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py build
$env:TEMP='G:\tmp'; $env:TMP='G:\tmp'; . G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash
```

40 MHz pattern source:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
```

Backend benchmark:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 40000000 --active-channels 16 --seconds 2 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2 --timeout-ms 10000 --quiet
```

Logs:

- `capture/la_compact_stage_20260618/`
- `capture/la_compact_stage_sharedq_20260618/`
- `capture/la_compact_stage_final_20260618/`

## Results

| Variant | Result | Key data |
|---|---|---|
| previous 3-stage default | fail | repeated runs had `raw_overflow=218..395`, `stage_acq_fail=1`, `stage_acq_max=2917..3462us`, internal largest block about `31KB` |
| compact-only first run | fail but improved stage tail | `raw_overflow=298`, `psram_overflow=0`, `stage_acq_fail=0`, `stage_acq_max=698us`, internal free/largest `140964/73728` |
| compact + shared queue | severe fail | `raw_overflow=42265`, `psram_overflow=1`, `stage_acq_fail=1`, `stage_acq_max=5167us` |
| final compact-only flashed build | fail | `raw_overflow=485`, `psram_overflow=1`, `stage_acq_fail=1`, `stage_acq_max=2595us`, internal free/largest `140964/73728` |

Final 40 MHz run:

- Observed raw input: `73.041 MB/s`
- Encoded raw throughput: `72.900 MB/s`
- Written compressed data: `18.596 MB/s`
- Block interval: `404us`
- Worker totals: worker0 `490/4578us`, worker1 `650/1409us`
- Encode totals: worker0 `472/4561us`, worker1 `627/1175us`
- Frame size: min/avg/max `6503/8244/9794B`
- Stage acquire: avg/max `3/2595us`
- DMA2D writer: avg/max `96/1109us`

A 30 MHz boundary run was attempted, but `la-hw-pattern-start` returned a USB pipe error before the benchmark, so that capture is not treated as valid evidence.

## Findings

Compact staging is useful. It reduces internal RAM pressure and gives a larger internal largest-free-block (`73728` bytes), which is a clear improvement over the previous 3-stage full-size configuration.

Compact staging is not sufficient for 40 MHz continuous capture. Average processing is close to the required block interval, but the worst-case encode/stage tail still reaches milliseconds, causing raw queue overflow.

The shared ready queue should not be enabled. It made the worker distribution uneven (`3221/1673`) and increased stage-acquire stalls, producing much worse overflow than separate queues.

The current bottleneck remains tail latency, not PSRAM bandwidth. DMA2D writer average is small, but occasional writer/stage-acquire/worker encode tails exceed the buffering margin.

## Next steps

1. Keep compact staging as the default memory layout for now.
2. Do not pursue shared queue further in this form.
3. Add a writer-owned nonblocking output pipeline so encode workers never wait on stage acquisition in the hot path.
4. Revisit dual-core block splitting only with persistent worker state and multiple outstanding jobs, not per-block FreeRTOS notify/join.
5. After nonblocking output staging, retest 30/40 MHz with valid pattern-start confirmation and LA marker captures.
