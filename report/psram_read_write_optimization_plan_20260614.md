# PSRAM Read/Write Optimization Plan

Date: 2026-06-14

Base commit: `f49f48c report: analyze psram bandwidth gap root cause`

## Goal

Improve practical ESP32-P4 PSRAM read/write bandwidth for HB Probe Node workloads, especially:

- 40 MHz x 16 channel bounded LA raw capture
- future concurrent high-speed SWD/SWO
- USB-to-SPI/I2C/I3C/GPIO bridge traffic
- post-capture readback and decoding

The target is not to claim 800 MB/s application bandwidth. The target is to maximize usable sustained bandwidth on real CPU/DMA/AXI/MSPI paths and identify safe operating envelopes.

## Current Baseline

Observed configuration:

- PSRAM: 200 MHz DDR HEX data mode
- CPU: 360 MHz
- L2 cache: 128 KiB, 64 B line
- PSRAM read dummy: 26 cycles
- PSRAM write dummy: 12 cycles
- AXI request enabled
- read/write splice enabled
- AXI-DMA burst selector supports 128 B

Current measured practical results:

- CPU write/read PSRAM: roughly 80-115 MB/s depending on path
- CPU PSRAM->PSRAM memcpy: roughly 52-55 MB/s
- IDF async DMA PSRAM->PSRAM:
  - small request: about 19 MB/s
  - 8192 B request, 128 B burst, 4 outstanding: about 95 MB/s
- direct PARLIO/GDMA write to app-owned PSRAM payload:
  - about 75-80 MB/s active capture window at 40 MHz x 16 channel

The strongest observed software lever so far is request granularity and pipelining.

## Optimization Strategy

### 1. Prefer One-Way DMA Paths

For high-rate capture, optimize the dataflow to avoid PSRAM->PSRAM copies.

Preferred capture path:

```text
PARLIO + BitScrambler -> GDMA -> PSRAM raw payload
```

Avoid during capture:

- ISR memcpy into PSRAM
- CPU RAW packing into PSRAM
- PSRAM->PSRAM compaction
- CPU scanning trigger data in PSRAM
- USB streaming from the same PSRAM window

Reason:

PSRAM->PSRAM copy consumes both read and write bandwidth. A 100 MB/s PSRAM->PSRAM copy is closer to 200 MB/s external payload traffic before overhead.

### 2. Use Direct App-Owned DMA Payloads for Burst Capture

For raw burst capture, keep using:

- `partial_rx_en=true`
- `indirect_mount=false`
- app-owned PSRAM DMA payload
- no encode during capture
- no USB LA streaming during capture

This avoids the driver internal buffer copy and application ISR copy.

Production implication:

- normal streaming path remains for lower sample rates
- high-rate LA uses explicit raw-buffer mode

### 3. Increase Transaction/Descriptor Granularity

The benchmark shows 2048 B requests are poor and 8192 B requests are much better. Next optimization should move from IDF request-level async memcpy to a direct descriptor-ring benchmark.

Target descriptor payload sizes:

- 4095 B
- 8192 B
- 16384 B
- 32768 B
- 65536 B if supported by descriptor/chaining constraints

For PARLIO raw-memory receive, keep testing:

- `rx-bytes=32768`
- larger only if the driver and callback cadence remain stable

### 4. Enable and Test Data Burst and Descriptor Burst Separately

AXI-DMA has separate controls for:

- data burst size
- input descriptor burst enable
- output descriptor burst enable

Test matrix:

- data burst: 32 / 64 / 128 B
- descriptor burst: off / on
- priority: default / high
- weighted arbiter: off / on

Do not assume bigger is always better. Validate data integrity on every case.

### 5. Pipeline Outstanding Work

Public API benchmark improved up to 4 outstanding requests. A lower-level descriptor-ring path should keep DMA continuously fed without per-request wait.

Test:

- outstanding descriptors or transfer windows: 1 / 2 / 4 / 8 / 16
- measure whether throughput saturates
- check whether USB/control responsiveness degrades

Expected:

- 1 is too low for copies
- 4 may already saturate current public API path
- descriptor-ring path may need different depth

### 6. Tune Arbitration Under Load

Current dumped state uses mostly default arbitration:

- `AXI_DMA.weight_en=0`
- DMA priorities are 0
- HP-System WRR is default

Need controlled experiments for:

- AXI-DMA RX/TX channel priority
- AXI-DMA weighted arbiter enable and weights
- AXI-DMA arbitration timeout
- PSRAM controller AXI arbiter weight/priority
- HP-System WRR fields

Measure both raw bandwidth and system side effects:

- USB control latency
- LA callback jitter
- rx_overflow
- DAP/SWD command latency if active

### 7. Reduce Flash/Cache Contention

For benchmarks and hot capture code:

- place benchmark hot loops in IRAM
- avoid flash-resident lookup tables in hot path
- avoid logging during measurement
- compare USB idle vs USB active
- compare code path with interrupts minimized vs normal firmware load

Reason:

SPI flash and PSRAM share external-memory/cache infrastructure. Even if not sharing exactly the same data pins at a given instant, cache misses and external-memory arbitration can reduce available PSRAM service rate.

### 8. Preserve Cache-Coherent DMA Rules

For all DMA-visible buffers:

- use `MALLOC_CAP_DMA`
- use 64 B alignment
- perform `esp_cache_msync()` where CPU reads DMA-written PSRAM after stop
- do not pass PSRAM buffers directly to USB DWC2/TinyUSB DMA unless proven safe; USB aggregate buffers stay internal DMA memory

### 9. Use Direction-Specific Product Policies

Recommended runtime policy:

- 40 MHz x 16 channel LA: direct PSRAM raw-buffer only
- normal USB streaming: guard above tested safe rate
- post-capture readback: chunked USB read after capture stop
- bridge traffic during 40 MHz capture: initially disallow or rate-limit until contention tests pass
- CPU trigger scanning: do not scan full PSRAM in real time; use GPIO coarse trigger first, then post-capture decode

## Test Plan

### A. Baseline Confirmation

Run before each optimization series:

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-reg-dump
code/hbprobe/tools/hbprobe_bulk.py psram-bench \
  --buffer-bytes 4194304 \
  --iterations 2 \
  --chunk-bytes 32768 \
  --dma-transfer-bytes 8192 \
  --alignment 64 \
  --dma-burst 128 \
  --outstanding 4 \
  --quiet
```

Record:

- CPU frequency
- PSRAM clock/mode
- PSRAM error interrupt bits
- AXI-DMA burst registers
- PSRAM free/largest block

### B. Direct Descriptor-Ring DMA Benchmark

Implement a benchmark separate from production data paths:

```text
HBPROBE_REQ_PSRAM_DMA_RING_BENCH
```

Modes:

- internal -> PSRAM
- PSRAM -> internal
- PSRAM -> PSRAM
- PSRAM -> checksum sink if possible

Parameters:

- total bytes
- descriptor payload bytes
- data burst size
- descriptor burst enable
- outstanding/ring depth
- source/destination alignment
- page-cross offset
- channel priority
- arbiter mode

Metrics:

- total bytes
- active DMA window us
- setup us
- completion us
- B/s, MB/s, MiB/s
- checksum/verify pass
- DMA error registers
- PSRAM error bits

This benchmark should prebuild descriptors before timing. It should avoid per-transfer semaphore waits inside the measured window.

### C. Direction Sweep

For each descriptor size and burst:

| Direction | Purpose |
|---|---|
| internal -> PSRAM | write-only PSRAM limit |
| PSRAM -> internal | read-only PSRAM limit |
| PSRAM -> PSRAM | copy/post-processing limit |
| PARLIO -> PSRAM | real LA raw capture limit |

Primary matrix:

```text
descriptor_payload = 4095, 8192, 16384, 32768
data_burst = 32, 64, 128
descriptor_burst = 0, 1
alignment = 64, 2048
page_cross = 0, 1
```

Stop expanding the matrix when a clear plateau appears.

### D. Arbitration Sweep

Keep the fastest stable descriptor/burst settings from C, then sweep:

```text
dma_priority = 0, 3, 5
dma_weight_enable = 0, 1
dma_weight = low/default/high
psram_axi_weight_enable = 0, 1
psram_read_write_weight = default/write-biased/read-biased
```

Run under three loads:

1. benchmark only
2. benchmark + USB bulk traffic
3. benchmark + SWD/JTAG or bridge-like GPIO/SPI traffic if available

Pass condition:

- no data corruption
- no PSRAM error bits
- no USB disconnect/control timeout
- improved throughput or reduced jitter

### E. Direct Raw LA Capture Contention Test

Use the existing raw-buffer path:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 40000000 \
  --payload-bytes 8388608 \
  --target-bytes 8323072 \
  --rx-bytes 32768 \
  --quiet
```

Then repeat with additional load:

- USB IN readback immediately after capture
- USB OUT traffic during capture if safe
- SWD IDCODE polling
- SPI bridge synthetic traffic

Metrics:

- active callback-window B/s
- start-to-done B/s
- rx_overflow
- edata_out_of_range
- descriptor_wrap_count
- capture_done
- USB command latency
- bridge latency

### F. Normal Streaming Regression

After each low-level change:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 \
  --seconds 1 \
  --quiet
```

Expected:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`

Also keep the guard:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 \
  --seconds 0.1 \
  --quiet
```

Expected:

- rejected before normal streaming start
- recommends raw-buffer capture

## Success Criteria

Short term:

- direct PSRAM write path consistently sustains 80 MB/s active window
- PSRAM readback path improves beyond current 100-115 MB/s class if possible
- PSRAM->PSRAM copy benchmark improves beyond current 95-130 MB/s class with descriptor ring
- no regression in 5 MHz normal LA streaming

Medium term:

- quantify safe concurrency envelope for:
  - 40 MHz LA raw burst
  - USB readback
  - SWD/JTAG
  - bridge traffic
- choose firmware policy for mutually exclusive high-bandwidth modes

Do not use theoretical 800 MB/s as a pass/fail threshold. Use measured active-window throughput, overflow counters, and data-integrity checks.

## Recommended Next Patch

Add a benchmark-only direct AXI-GDMA descriptor-ring test:

- no production path changes
- direct register/HAL setup where needed
- prebuilt descriptors
- explicit data burst and descriptor burst controls
- direction-specific modes
- arbitration knobs
- checksum validation

Suggested report name after implementation:

```text
report/psram_direct_axi_dma_ring_benchmark_20260614.md
```
