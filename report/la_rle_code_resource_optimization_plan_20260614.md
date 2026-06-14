# LA RLE Code and ESP32-P4 Resource Optimization Plan - 2026-06-14

## Scope

This report analyzes the current ESP32-P4 LA compression path after commit
`ab8278f la: add internal rle spi benchmark`.

Focus:

- current C RLE benchmark and RAW pack code
- current BitScrambler assembly program
- generated RISC-V assembly for the hot path
- ESP32-P4 resources that could help LA capture/compression
- practical optimization plan for 40 MHz x 16ch dense SPI-like traffic

No firmware behavior was changed for this report.

## Current Measured Baseline

From `report/la_internal_rle_spi_benchmark_20260614.md`:

| Case | Input | Block Budget | Total avg/max | RLE avg/max | PSRAM write avg/max | Result |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 16x4, 16ch, 40 MHz | 80.0 MB/s | 52 us | 2744/2791 us | 2709/2745 us | 33/49 us | no |
| 8x8, 8ch, 40 MHz | 40.0 MB/s | 103 us | 2109/2141 us | 2072/2097 us | 35/48 us | no |
| 16x4, 9ch, 40 MHz | 80.0 MB/s front-end | 52 us | 1537/1551 us | 1530/1543 us | 5/7 us | no |
| 16x4, 12ch, 40 MHz | 80.0 MB/s front-end | 52 us | 2047/2064 us | 2037/2054 us | 7/10 us | no |
| 16x4, 15ch, 40 MHz | 80.0 MB/s front-end | 52 us | 2511/2515 us | 2500/2506 us | 9/12 us | no |

For the target 16ch case, current CPU RLE is about 53x slower than the real-time block budget.
PSRAM write is not the primary bottleneck in this benchmark.

## BitScrambler Program

File: `code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm`

The current program converts four 16-bit sample-major PARLIO samples into one 8-byte group:

```text
Input:
  sample0[15:0], sample1[15:0], sample2[15:0], sample3[15:0]

Output:
  byte0: ch0 samples0..3 in bits0..3, ch1 samples0..3 in bits4..7
  byte1: ch2 samples0..3 in bits0..3, ch3 samples0..3 in bits4..7
  ...
  byte7: ch14 samples0..3 in bits0..3, ch15 samples0..3 in bits4..7
```

This is a fixed 16-channel, 4-sample, channel-pair-nibble transpose. It is not an intentional compression format. It is a compact and simple transform that makes later channel-major packing possible, but it is not CPU-friendly for RLE.

Consequences:

- 40 MHz x 16ch input to CPU is always `sample_rate * 2 = 80 MB/s`.
- 9-15 active channels still use the same 16-channel 8-byte group. The front-end input rate does not shrink.
- Extracting one channel bit requires group, pair, nibble, and sample-bit calculations.
- A high-rate codec should prefer byte-aligned per-channel units, for example 8 samples per channel byte.

## Current C Hot Path

Relevant code in `code/hbprobe/main/hbprobe_la.c`:

- `hbprobe_la_channel_bit_at()`
- `hbprobe_la_rle_bench_bit_at()`
- `hbprobe_la_rle_bench_encode_channel()`
- `hbprobe_la_rle_bench_pack_raw_channel()`
- `hbprobe_la_rle_bench_encode_block()`

Current benchmark flow:

1. Generate one BitScrambler-format raw block in internal RAM.
2. For each active channel, try RLE by reading one bit per sample.
3. Abort the RLE attempt when encoded length is no longer smaller than raw channel payload.
4. If aborted or not useful, run RAW fallback packing for that channel.
5. Copy encoded frame into PSRAM.

The main issue is step 2. Dense SPI traffic makes SCK and random MOSI/MISO fall back to raw, but the firmware still spends a large amount of CPU first proving that RLE is bad.

## RISC-V Assembly Evidence

Build settings currently include `CONFIG_COMPILER_OPTIMIZATION_SIZE=y`; compile commands show `-Os`.

`hbprobe_la_channel_bit_at()` is a standalone function in flash:

```text
4000eef0 <hbprobe_la_channel_bit_at>:
  srli  a5,a1,0x2        ; sample / 4
  slli  a5,a5,0x3        ; group * 8
  srli  a4,a2,0x1        ; channel / 2
  add   a0,a0,a5
  add   a0,a0,a4
  lbu   a0,0(a0)
  slli  a2,a2,0x2
  andi  a1,a1,3
  andi  a2,a2,4
  or    a2,a2,a1
  sra   a0,a0,a2
  andi  a0,a0,1
  ret
```

`hbprobe_la_rle_bench_bit_at()` is also standalone. For the current 16x4 layout it jumps to `hbprobe_la_channel_bit_at()`:

```text
400105d6 <hbprobe_la_rle_bench_bit_at>:
  li    a4,2
  beq   a1,a4,...        ; 8x8 layout special path
  mv    a1,a2
  mv    a2,a3
  j     4000eef0 <hbprobe_la_channel_bit_at>
```

Inside `hbprobe_la_rle_bench_encode_block.constprop.0`, the RLE scan calls this helper for every sample:

```text
40010ed6: jal 400105d6 <hbprobe_la_rle_bench_bit_at>  ; initial bit
...
40010eec: jal 400105d6 <hbprobe_la_rle_bench_bit_at>  ; per-sample bit
40010ef4: bne ...
40010f04: bltu s9,s7,40010ee2                         ; sample loop
```

When RLE is rejected, the code then calls RAW fallback:

```text
40011032: jal 4000ef12 <hbprobe_la_pack_raw_channel_fast>
```

This confirms the benchmark is dominated by per-bit extraction and call overhead. The algorithm is working at the wrong granularity for 40 MHz x 16ch.

## Available ESP32-P4 Resources

The local ESP-IDF `soc_caps.h` for ESP32-P4 reports:

| Resource | Present | Possible use | Limitation |
| --- | --- | --- | --- |
| Dual HP CPU cores | yes, `SOC_CPU_CORES_NUM=2` | pin capture/control on one core and codec on the other | does not remove per-bit codec cost by itself |
| PARLIO RX | yes, max width 16 | already the right 16ch capture front-end | no compression |
| BitScrambler | yes | transpose sample-major into codec-friendly layouts; can load LUT | not a general variable-length RLE engine |
| AXI GDMA / DW-GDMA | yes | direct raw burst to PSRAM, memory copy, peripheral DMA | helps movement, not branchy variable-length RLE |
| DMA2D | yes | M2M, 2D stride/macroblock/reorder, byte scramble, PSRAM copies | image/block transform model; not a variable-length bitstream encoder |
| AXI ICM QoS | yes | prioritize GDMA/DMA2D/CPU/USB memory traffic | useful for bandwidth isolation, not codec logic |
| L2 AHB burst buffer | yes | may improve AHB burst access to L2 memory | local SRAM access tuning only |
| ETM | yes | trigger/timestamp/automation glue | not compression |
| RMT | yes, DMA supported | SWO, waveform/timing assist, trigger tests | not 16ch synchronous LA compression |
| PCNT | yes | coarse edge/frequency counting on limited signals | not full 16ch sample stream |
| PPA/JPEG/H.264 | yes | image/video processing | not useful for LA RLE payload |
| AES/SHA DMA | yes | crypto/hash streaming | no usable RLE/entropy compression function |

The useful hardware resources are therefore:

1. BitScrambler for better fixed-format transforms.
2. Direct DMA to PSRAM for raw burst capture.
3. DMA2D/GDMA for block movement and possible 2D/stride transforms.
4. Dual-core scheduling and AXI QoS to keep capture, codec, USB, and bridge traffic isolated.

There is no local evidence of a hardware RLE or generic bitstream compressor in ESP32-P4.

## Key Bottleneck Diagnosis

The current 40 MHz failure is not primarily caused by PSRAM bandwidth.

For 16x4/16ch:

- A 4096-byte raw block represents 2048 samples.
- At 40 MHz the real-time budget is about 51.2 us per block.
- Current RLE encode alone is about 2709 us per block.
- PSRAM write is about 33 us per block.
- The current codec is about 53x too slow before PSRAM becomes the issue.

The root causes are:

1. Per-bit processing instead of nibble/byte unit processing.
2. Function calls in the sample/channel inner loop under `-Os`.
3. RLE trial on channels that are obviously high entropy.
4. RAW fallback after RLE rejection still requires additional packing work.
5. Current 16x4 layout is compact but not byte-aligned per channel.
6. 9-15 active channels do not reduce BitScrambler output bandwidth.

## Optimization Direction

### Phase 1: Specialized CPU Codec Benchmark

Goal: find the maximum realistic CPU-only codec rate before changing the capture path.

Actions:

- Split the benchmark codec into specialized functions:
  - `encode_16x4_spi_dense()`
  - `encode_8x8_spi_dense()`
  - later `encode_16x8()`
- Put the codec in IRAM and compile the codec source with `-O3`.
- Force inline bit/unit helpers; remove runtime layout branches in the hot loop.
- Add cycle counter timing, not only `esp_timer_get_time()`, for sub-100 us blocks.

Expected improvement: useful but not enough alone. Removing calls and `-Os` overhead may help by several times, not 50x.

### Phase 2: Unit-Level RLE Instead of Bit-Level RLE

For current 16x4:

- Process one channel nibble at a time: 4 samples per unit.
- Use a small LUT indexed by `(previous_level, nibble)`:
  - first bit
  - last bit
  - transition count
  - prefix run length
  - suffix run length
  - all-zero/all-one flags

For 8x8 or future 16x8:

- Process one channel byte at a time: 8 samples per unit.
- Use a `(previous_level, byte)` LUT with the same metadata.

This reduces loop count and branch density:

- 16x4: 2048 sample tests/channel -> 512 nibble units/channel.
- 8x8: 4096 sample tests/channel -> 512 byte units/channel.
- 16x8: 2048 sample tests/channel -> 256 byte units/channel.

RLE varints should only be emitted after unit analysis. High-transition units should trigger early RAW classification.

### Phase 3: Entropy-First Channel Policy

Dense SPI needs adaptive per-channel codecs:

| Signal | Expected behavior | Recommended codec |
| --- | --- | --- |
| CS | long idle/active runs | edge/RLE |
| SCK | regular high transition density | clock codec or RAW |
| MOSI/MISO high-entropy payload | near random | RAW |
| MOSI/MISO low-entropy payload | repeated bytes/idles | RLE or byte-pattern codec |

Do not run full RLE trial first. Use a cheap estimator:

- inspect first 32-128 channel units
- count transitions or non-constant units
- if estimated RLE length is near raw length, choose RAW immediately
- if periodic toggle is detected, choose clock codec
- only low-entropy channels enter full RLE

For four dense SPI buses at 40 MHz:

- 4 CS channels should compress well.
- 4 SCK channels should not use generic RLE.
- 8 data channels should usually stay RAW for pseudo-random traffic.

This matches the measured ratio around 1.3x. The product should not expect generic RLE to make arbitrary dense SPI streamable over USB HS.

### Phase 4: BitScrambler Layout Variants

The current 16x4 layout is acceptable for raw capture, but poor for CPU codecs.

Recommended new benchmark-only BitScrambler programs:

1. `8x8` for <=8 active channels:
   - 8 bytes per 8 samples.
   - one byte per channel.
   - halves front-end bandwidth versus current fixed 16ch path.

2. `16x8` for 16 active channels:
   - 16 bytes per 8 samples.
   - one byte per channel.
   - same 80 MB/s front-end bandwidth at 40 MHz, but easier/faster codec access.

3. Optional active-packed 9-15ch layouts:
   - 9-15 bytes per 8 samples.
   - reduces bandwidth for 9-15ch instead of forcing full 16ch.
   - more BitScrambler programs and host metadata to manage.

Safest first implementation target: `8x8` for <=8ch, because it is easy to validate and gives immediate bandwidth and CPU benefits for common SPI/SWD/JTAG use cases.

### Phase 5: Pipeline and Memory Scheduling

After the codec itself is no longer 10x-50x too slow:

- Use one HP core for capture/control and one HP core for encode/write.
- Keep ISR short; do not do codec work in PARLIO ISR.
- Use direct PARLIO DMA to PSRAM for bounded raw buffer capture at high rates.
- Use internal SRAM staging for compressed frames before PSRAM ring writes.
- Use AXI QoS experiments to prioritize PARLIO/GDMA writes during capture and USB later.
- Use DMA2D/GDMA for bulk movement where the data format is fixed-size; do not expect DMA2D to emit variable-length RLE.

## Proposed Next Benchmarks

Add a benchmark-only `la-rle-bench-fast` or extend `la-rle-bench` with implementations:

| Impl | Purpose |
| --- | --- |
| `bitwise-current` | current baseline |
| `bitwise-inline-o3` | quantify compiler/function-call gain |
| `unit-lut-16x4` | nibble-unit RLE for current BitScrambler output |
| `unit-lut-8x8` | byte-unit RLE for <=8ch future layout |
| `entropy-raw-first` | skip RLE on high-entropy channels |
| `spi-aware` | CS=edge/RLE, SCK=clock/raw, data=entropy-selected |

Report per block:

- cycles/us per channel class
- channel decision
- RLE useful channels
- raw fallback channels
- encoded bytes
- PSRAM write time
- real-time margin at 10/20/40 MHz

Success criteria for 40 MHz x 16ch:

- 4096B current 16x4 block: encode+write <= 51 us.
- If using 16x8 with 4096B block: block sample count and budget must be recalculated.
- If not meeting this target, report maximum sustainable sample rate per layout and channel count.

## Product-Level Recommendation

For HB probe node on ESP32-P4 alone:

- Support 40 MHz x 16ch raw bounded burst using direct PSRAM DMA.
- Do not advertise 40 MHz x 16ch continuous compressed streaming for arbitrary dense traffic yet.
- Use adaptive codecs for practical digital buses:
  - edge/RLE for low-entropy channels
  - clock codec for clock channels
  - RAW for high-entropy data channels
- Add <=8ch byte-aligned BitScrambler mode first, because it gives the best near-term return.
- Keep the FPGA front-end option for continuous high-rate compression or USB-streaming claims beyond what P4 CPU can sustain.

The current benchmark result is not a dead end, but it shows that generic per-sample RLE is the wrong first compression primitive for 40 MHz dense SPI. The next useful work is a specialized unit-LUT + entropy-first codec benchmark, not further PSRAM tuning.
