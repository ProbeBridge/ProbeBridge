# LA DMA2D Worker Slot Ring, 2026-06-18

## Scope

- Continue the LA PRLE backend optimization after encoder-owned DMA2D.
- Goal: allow each encoder worker to keep processing the next raw block while previous DMA2D copies are still queued/running.
- Keep the existing USB/status protocol unchanged.

## Code Changes

- `code/hbprobe/main/hbprobe_la.c`
  - Added `HBPROBE_LA_PRLE_WORKER_DMA2D_SLOT_COUNT = 2`.
  - Replaced the per-worker single DMA2D state with `[worker][slot]` arrays:
    - TX/RX descriptors
    - transaction object
    - completion semaphore
    - in-flight flag
    - output stage index
    - start timestamp and length
  - `hbprobe_la_prle_worker_dma2d_poll()` now scans all slots.
  - `hbprobe_la_prle_worker_dma2d_start()` now:
    1. polls completed slots,
    2. submits to a free slot,
    3. only waits when every slot for that worker is full.
  - Worker exit/stop now completes all in-flight slots.
  - CH2/GPIO32 marker is repurposed from backlog watermark to DMA slot-full wait in this build.

## Validation

Build:

- `idf.py build` passed.

Flash:

- `idf.py -p COM23 flash` passed.

40 MHz PRLE backend benchmark:

- Command log: `capture/la_dma2d_slot_ring_20260618/slot_ring_40m_3s.log`
- Result:
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
  - `direct_completed_blocks=7425`
  - `direct_encoded_blocks=7425`
  - `dma2d_write_avg/max=16/764 us`
  - `encode_avg/max=476/1403 us`
  - fake USB stream: `146.653 MB/s`

Marker capture:

- SR: `capture/la_dma2d_slot_ring_20260618/slot_ring_markers_ch0_trig_100m_1s.sr`
- DSL: `capture/la_dma2d_slot_ring_20260618/slot_ring_markers_ch0_trig_100m_1s.dsl`
- PWM summary: `capture/la_dma2d_slot_ring_20260618/slot_ring_markers_pwm_summary.txt`
- Capture setup:
  - CH0/GPIO26: DMA2D submit-to-EOF marker
  - CH1/GPIO27: worker0 active
  - CH2/GPIO32: DMA slot-full wait marker
  - CH3/GPIO33: worker1 active
  - trigger: CH0 rising
  - sample rate: 100 MHz
  - samples: 100000000

PWM summary:

- CH0: `n=1967`, median duty `10.365%`
- CH1: `n=1016`, median duty `62.715%`
- CH2: `n=0`
- CH3: `n=1015`, median duty `78.398%`

CH2 had no detected PWM windows in the 1 s capture. That means the two-slot ring avoided observable worker-side DMA slot-full waits in this run. Remaining 40 MHz pressure is still dominated by encode latency and raw queue high watermark, not by DMA slot availability.

## Notes

- `sigrok-cli` returned a non-zero code with `kingst-la2016: Manufacture date fails checksum test`, but the `.sr` file was produced and converted to `.dsl` successfully.
- Internal free memory remains tight:
  - `internal_free_bytes=68852`
  - `internal_largest_free_block=31744`

## Next Steps

1. Add real counters for DMA slot-full wait count/max wait time into the PRLE status struct when the USB/status protocol can be revised.
2. Focus next optimization on encode tail latency:
   - split one raw block across both cores by channel-pair groups, then merge output headers;
   - keep all encode scratch/output in internal RAM;
   - keep DMA2D only for final internal-to-PSRAM movement.
3. After raw overflow is zero over longer runs, switch fake USB stream to real LA IN EP streaming and measure total product-path throughput.
