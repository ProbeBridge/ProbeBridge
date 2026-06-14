# PSRAM Bandwidth Gap Root Cause

Date: 2026-06-14

Base commit: `0cddb91 bench: add psram burst alignment matrix`

## Question

The ESP32-P4 board is configured for 200 MHz DDR HEX PSRAM. The raw data-phase pin rate is often described as:

```text
200 MHz * 2 DDR edges * 16 data bits / 8 = 800 MB/s
```

Measured CPU and DMA copy bandwidth is much lower, often in the 50-130 MB/s range. This report consolidates the current evidence and explains the likely causes.

## Current Evidence

Runtime register dump confirms the board is not accidentally running PSRAM in a slow mode:

- CPU: 360 MHz
- PSRAM clock source: MPLL 400 MHz
- PSRAM MSPI bus: 200 MHz
- PSRAM DDR: enabled
- PSRAM HEX data: enabled
- PSRAM command/address: octal
- AXI PSRAM request: enabled
- read/write splice: enabled
- read dummy cycles: 26
- write dummy cycles: 12
- PSRAM error interrupt bits: 0

Relevant source/header evidence from local ESP-IDF:

- `mspi_ll.h` explicitly constrains PSRAM frequency by AXI frequency to avoid FIFO underflow.
- `psram_ctrlr_ll.h` shows HEX data mode, AXI request enable, read/write splice, PSRAM AXI arbiter weight controls, split transaction controls, page-size controls, and dummy-cycle controls.
- `axi_dma_ll.h` and `axi_dma_struct.h` show AXI-DMA data burst sizes up to 128 B, descriptor burst enable bits, per-channel priority/weight fields, and global weighted arbitration controls.
- `hp_system_struct.h` shows TCM/AXI WRR fields and PSRAM/flash address interchange controls.

The latest burst/alignment/outstanding matrix showed:

| Case | Result |
|---|---:|
| PSRAM->PSRAM, 2048 B request, burst 32, outstanding 1 | 19.3 MB/s async |
| PSRAM->PSRAM, 4095 B request, burst 128, outstanding 4 | 43.6 MB/s async |
| PSRAM->PSRAM, 8192 B request, burst 128, outstanding 4 | 94.6 MB/s async |
| PSRAM->PSRAM, 8192 B request, burst 128, outstanding 8 | 94.7 MB/s async |

AXI-DMA register snapshots confirmed the benchmark really programmed different burst selectors, including 128 B burst. Alignment to 2 KiB and deliberate 2 KiB page crossing did not materially change the sampled results.

Previous CPU/DMA benchmark snapshots showed:

| Path | Typical Result |
|---|---:|
| CPU write32 PSRAM | ~78-81 MB/s |
| CPU read32 PSRAM checksum | ~81 MB/s |
| CPU memset PSRAM | ~82-86 MB/s |
| CPU memcpy PSRAM->internal | ~104-114 MB/s |
| CPU memcpy internal->PSRAM | ~85-88 MB/s |
| CPU memcpy PSRAM->PSRAM | ~52-55 MB/s |
| DMA internal->PSRAM, burst 32/64 | ~116 MB/s |
| DMA PSRAM->internal, burst 64 | ~116 MB/s |
| DMA PSRAM->PSRAM, burst 64 | ~131 MB/s in the older blocking sweep |

Direct PARLIO/BitScrambler to app-owned PSRAM DMA payload is a different path. It has already observed roughly 75-80 MB/s at 40 MHz x 16 channel raw capture, because it is mostly one-way peripheral DMA write into PSRAM and avoids CPU copy/pack/USB streaming during capture.

## Why 800 MB/s Is Not a Software Copy Number

The 800 MB/s figure is only the theoretical data-phase pin bandwidth. It assumes continuous payload transfer on every DDR edge, with no command, address, dummy, turnaround, controller gap, arbitration delay, cache miss handling, descriptor overhead, or read/write direction switch.

The application-visible path is:

```text
CPU or DMA
  -> AXI matrix / arbitration
  -> cache/MMU and cache maintenance if CPU or DMA-visible memory is involved
  -> MSPI/PSRAM controller bridge and FIFO
  -> PSRAM command/address/dummy/data phases
  -> possible page/split transaction behavior
```

That path cannot be equated with the PSRAM data-pin line rate.

For PSRAM->PSRAM copy, each useful output byte normally requires at least:

- one byte read from PSRAM
- one byte written back to PSRAM

So a measured 94.6 MB/s copy is already about 189.2 MB/s of external PSRAM payload traffic before command/address/dummy/controller overhead. It should not be compared as `94.6 / 800` without accounting for the read plus write traffic.

## Root Causes Ranked

1. Transaction and request granularity dominate the measured DMA-copy path.

   The matrix changed only request size/outstanding/burst/alignment, yet PSRAM->PSRAM async bandwidth moved from ~19 MB/s to ~95 MB/s. That is too large to be explained by PSRAM clock mode. It points to fixed per-request costs: descriptor setup, driver queueing, callback/semaphore completion, cache synchronization, and GDMA start/finish overhead.

2. PSRAM->PSRAM copy consumes both read and write bandwidth.

   Copy benchmarks are not equivalent to LA raw capture. A copy performs a read stream and a write stream through the same external-memory subsystem. Direct LA raw-buffer capture is closer to one write stream and is therefore much easier to sustain at 80 MB/s.

3. MSPI/AXI bridge and FIFO behavior are real bottlenecks.

   ESP-IDF's P4 MSPI LL explicitly says PSRAM frequency is constrained by AXI frequency to avoid FIFO underflow. That is a strong local clue that the bridge/FIFO/AXI side cannot always feed or drain the raw PSRAM pin data phase continuously.

4. Command/address/dummy cycles and direction changes reduce bus efficiency.

   Runtime dump shows 26 read dummy cycles and 12 write dummy cycles, plus 16 command bits and 32 address bits. Large bursts amortize this cost; small request sizes do not. This matches the measured improvement from 2048 B to 8192 B requests.

5. Default arbitration is not tuned for maximum DMA-to-PSRAM bandwidth.

   The benchmark register dump showed:

   - `AXI_DMA.weight_en=0`
   - `AXI_DMA.arb_timeout=0`
   - `AXI_DMA.in_pri/out_pri=0`
   - `HP_SYSTEM.tcm_ram_wrr_config=0x826ed93f`

   AXI-DMA and the PSRAM controller both expose priority/weight controls, but the current benchmark mostly uses default arbitration. Under real firmware load, CPU instruction fetch, data cache misses, USB, interrupts, and other DMA clients can steal slots.

6. CPU memcpy numbers are cache and implementation limited.

   CPU PSRAM loops around 80-115 MB/s do not imply the physical PSRAM pins are limited to that rate. They reflect CPU load/store issue rate, cache line fill/writeback behavior, write allocate/writeback costs, and external-memory miss handling.

7. The public `esp_async_memcpy()` benchmark is not a raw descriptor-ring bandwidth test.

   The current benchmark still goes through the IDF async memcpy request path. It is useful for practical firmware costs, but it includes more software and synchronization overhead than a hand-built AXI-GDMA descriptor ring.

## Ruled Out

- Wrong PSRAM clock/mode: ruled out by runtime register dump.
- AXI-GDMA burst limited to 16/32/64 B: ruled out; 128 B selector reaches AXI-DMA registers.
- Simple 2 KiB alignment or one sampled 2 KiB page-cross effect: not a large factor in the tested cases.
- USB as the cause of raw-memory benchmark limits: direct raw-memory benchmarks do not stream USB LA data during capture.

## Product Implications

Do not claim 800 MB/s application-level PSRAM copy bandwidth. It is a raw data-phase pin-rate upper bound.

For HB Probe Node design decisions:

- 40 MHz x 16 channel raw capture needs about 80,000,000 B/s of one-way write bandwidth.
- Direct PARLIO/BitScrambler to app-owned PSRAM DMA can plausibly meet this as bounded raw capture.
- Normal streaming capture at 40 MHz x 16 channel should not use the CPU raw-pack/RLE/USB streaming pipeline.
- CPU copies involving PSRAM should be avoided during high-rate capture.
- PSRAM->PSRAM post-processing is expensive because it consumes read and write bandwidth.
- High-speed SWD, USB bridge, SPI/I2C/I3C bridge, and LA burst capture must be scheduled as shared AXI/MSPI budget users, not as independent 800 MB/s consumers.

## Next Investigation

The next useful step is not another public-API memcpy sweep. It should be a lower-level benchmark based on registers and descriptor rings:

1. Build a direct AXI-GDMA descriptor-ring memory benchmark.
   - Prebuild descriptors once.
   - Use large descriptor nodes.
   - Enable/disable descriptor burst bits explicitly.
   - Use 64 B and 128 B data burst.
   - Avoid per-request semaphore/queue overhead inside the measured window.

2. Split direction tests.
   - PSRAM -> internal only.
   - Internal -> PSRAM only.
   - PSRAM -> PSRAM copy.
   - Direct peripheral/PARLIO -> PSRAM write.

3. Tune and dump arbitration.
   - AXI-DMA channel priority.
   - AXI-DMA weight enable/weights.
   - PSRAM controller AXI arbiter weight/priority.
   - HP-System WRR fields.

4. Isolate flash/cache contention.
   - Run hot benchmark code from IRAM.
   - Keep benchmark data out of flash-resident constants.
   - Compare USB idle vs USB active.

5. Use performance counters if available.
   - Investigate AXI performance monitor support on ESP32-P4.
   - Count external-memory stall, DMA wait, and arbitration events if exposed.

6. Test page/split controls only after the descriptor-ring benchmark exists.
   - PSRAM page size.
   - split transaction enable.
   - skip page corner behavior.

## Working Conclusion

The bandwidth gap is expected from the current access path. PSRAM is correctly configured at 200 MHz DDR HEX mode, but software-visible CPU/DMA copy bandwidth is limited by request granularity, read/write traffic, AXI/MSPI bridge and FIFO behavior, dummy/command/address overhead, arbitration, cache effects, and IDF async memcpy overhead.

The strongest measured lever so far is larger DMA request size and outstanding depth, not clock/mode changes. The strongest architecture lever for LA is to keep high-rate raw capture on a direct peripheral-to-PSRAM DMA path and avoid CPU PSRAM copy/pack during the capture window.
