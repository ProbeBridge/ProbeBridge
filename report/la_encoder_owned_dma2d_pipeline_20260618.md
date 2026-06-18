# LA PRLE Encoder-Owned DMA2D Pipeline, 2026-06-18

## Scope

- Target: optimize the bitscrambler/PARLIO RX -> internal RAM encode -> PSRAM backend path.
- External 16-bit PARLIO loopback was not available today; tests used existing 8-bit hardware pattern loopback and fake USB stream.
- SPM is not used for the hot path. Current assumption from measurement is that SPM is slower than internal RAM/L2 cache for this workload.

## Code Changes

- `code/hbprobe/main/hbprobe_la.c`
  - Added `HBPROBE_LA_PRLE_ENCODER_OWNED_DMA2D`.
  - Kept raw ring at 5 blocks and output stage pool at 6 stages for the final flashed build.
  - Removed the PSRAM writer task from the default direct block hot path.
  - Each encoder worker now owns its DMA2D descriptors, transaction object, completion semaphore, in-flight stage, and PSRAM block completion.
  - Workers poll their own previous DMA2D transfer at natural boundaries instead of waiting only once per loop.
  - DMA2D CH0 marker:
    - GPIO26 / CH0 goes high at DMA2D submit.
    - GPIO26 / CH0 goes low in the DMA2D RX EOF ISR callback.
  - Worker markers:
    - GPIO27 / CH1: worker0 active.
    - GPIO33 / CH3: worker1 active.
    - GPIO32 / CH2: backlog/watermark marker.

## DMA2D ISR Core Affinity

Checked local ESP-IDF source:

- `G:\esp32-s3\esp-idf\components\esp_driver_dma\src\dma2d.c`
- `dma2d_acquire_pool()` allocates TX/RX interrupts with `esp_intr_alloc_intrstatus()`.
- `dma2d_pool_config_t` exposes `pool_id` and `intr_priority`, but no callback-core or interrupt-affinity field.
- Therefore, with current IDF API, DMA2D callback core is not selected per transaction/callback. The practical way to test affinity is to call `dma2d_acquire_pool()` from a task pinned to the desired core and verify the ISR core with instrumentation.

This is a performance-isolation concern, not a functional requirement. The current callback only clears the CH0 DMA marker and gives a semaphore. If it runs on an encoder core, the direct ISR cost should be small; the risk is interrupt preemption/jitter on the encode hot path. Since the current test uses both cores for encoder workers, there is no truly idle core unless the pipeline is changed to one encoder core plus one USB/control/ISR core.

## Test Results

### Baseline Writer Task Problem

Earlier writer-task experiments showed writer priority tradeoffs:

- High writer priority reduced writer latency but preempted encoder and caused raw overflow.
- Lower writer priority reduced encoder disruption but starved output stages.
- Conclusion: the separate writer task was a scheduling/lifecycle bottleneck even though DMA2D itself is fast.

### Single Encoder Worker

Config:

- `raw_block_count=5`
- `output_stage_count=6`
- `worker0 only`
- encoder-owned DMA2D

Result:

- `raw_overflow=66842`
- `encode_avg/max=564/790 us`
- `block interval=404 us`

Conclusion: one core is not enough for current 40 MHz 16ch PRLE data shape. The earlier theoretical margin was invalid for this input because the effective block interval is ~404 us and encode average is above that on one worker.

### Dual Encoder Workers

Config:

- `raw_block_count=5`
- `output_stage_count=6`
- worker0 + worker1
- per-worker encoder-owned DMA2D

3 s run:

- `raw_overflow=19`
- `encode_avg/max=480/1443 us`
- `dma2d_avg/max=16/4059 us` as observed by worker completion timing
- `psram_avg/max=42/588 us`
- `usb_stream_submit/complete=7425/7425`
- `fake USB stream=146.393 MB/s`
- `stage_acquire_fail=0`
- `psram_overflow=0`

1 s run during marker capture:

- `raw_overflow=0`
- `completed/encoded=2475/2475`
- `dma2d_avg/max=17/787 us`
- `usb_stream=144.986 MB/s`

Conclusion: encoder-owned DMA2D removes the writer-task bottleneck. Remaining failures are rare raw queue/backpressure events caused by encode latency tails, not by PSRAM block allocation or DMA2D bandwidth.

### Marker Capture

Files:

- `capture/la_encoder_owned_dma2d_20260618/la_backend_markers_ch0_dma_isr_100m_1s_20260618_154920.sr`
- `capture/la_encoder_owned_dma2d_20260618/la_backend_markers_ch0_dma_isr_100m_1s_20260618_154920.dsl`
- `capture/la_encoder_owned_dma2d_20260618/la_backend_markers_ch0_dma_isr_100m_1s_20260618_154920.marker_summary.txt`

Summary:

- CH0 / DMA2D hardware window:
  - pulses: 2183
  - median high: 44.730 us
  - average high: 49.734 us
  - max high: 3490.530 us, first pulse includes startup artifact
- CH1 / worker0 active:
  - duty: 62.637%
  - median high: 553.270 us
- CH3 / worker1 active:
  - duty: 79.762%
  - median high: 706.335 us
- CH2 / backlog:
  - duty: 56.129%

The CH0 marker now represents DMA submit-to-RX-EOF callback, not delayed worker polling. DMA2D is usually much shorter than encode activity.

### raw6/stage4 Experiment

Tried to trade output stage depth for raw ring depth:

- `raw_block_count=6`
- `output_stage_count=4`

Result:

- Build/flash succeeded.
- LA bench start failed with USB pipe error.
- Device recovered after the failed start.

Conclusion: raw6/stage4 is not stable enough to keep. Final flashed build was reverted to raw5/stage6.

## Current Bottleneck

- DMA2D internal->PSRAM is not the throughput bottleneck.
- Output stage pool is not currently failing (`stage_acquire_fail=0`).
- Remaining issue is encode long-tail/backpressure:
  - worker1 encode max ~1.4 ms in 3 s test
  - raw queue high watermark reaches 5/5
  - rare raw overflow remains in longer 3 s runs

## Next Steps

1. Add ISR-core instrumentation for DMA2D RX EOF, then test acquiring the DMA2D pool from a task pinned to the less-loaded core.
2. Reduce encode tail:
   - split one raw block into smaller sub-blocks or pair groups;
   - use two workers on the same raw block, each encoding four channel pairs, then merge headers;
   - avoid any per-block work that can touch PSRAM/cache unexpectedly.
3. Revisit raw ring depth by reducing per-stage memory further only after proving stage4 crash cause.
4. Run the same benchmark with real USB EP IN instead of fake USB stream after backend raw overflow is zero over longer runs.
