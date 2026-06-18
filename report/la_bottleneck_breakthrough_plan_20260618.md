# LA Bottleneck And Breakthrough Plan - 2026-06-18

## Scope

This note summarizes the current logic-analyzer bottlenecks after pulling main
at commit `3b5d7cb` (`report: analyze prle rle emit optimization`).

The product target considered here is:

- HBProbe Basic with CMSIS-DAP v2, CDC/SWO, HB bridge, and LA sharing one
  ESP32-P4 USB HS device.
- LA baseline: 16 channels from PARLIO at up to 40 MHz, raw input about
  `40 MHz * 16 bit = 640 Mbit/s = 80 MB/s`.
- Future LA extensions: GP-SPI/QSPI 4-channel 80 MHz and possible OSPI DDR
  higher-rate modes.
- Product behavior must support bounded captures. Continuous live USB streaming
  is useful, but it must not be the only success condition.

## Key Evidence

The current front end has already shown that PARLIO plus BitScrambler can count
16-channel 40 MHz input without RX overflow when the callback only counts bytes:

| Path | Rate | Result |
| --- | ---: | --- |
| PARLIO count-only | 40 MHz x 16ch | about `79.9 MB/s`, no overflow |
| PARLIO copy-to-PSRAM | 20 MHz x 16ch | pass |
| PARLIO copy-to-PSRAM | 40 MHz x 16ch | start/control timeout/reset |

The 40 MHz raw input budget for one 32320-byte block is about `404 us`.

Recent PRLE profiles show that the full realtime PRLE path is far over that
budget:

| Case | Block Budget | Total Avg | Over Budget | Important Costs |
| --- | ---: | ---: | ---: | --- |
| 40 MHz mixed-clock PRLE | `404 us` | `2667 us` | `6.6x` | pair encode, compact, append |
| 40 MHz PWM/internal PRLE | `404 us` | `2160 us` | `5.3x` | pair encode, append, writer |
| 40 MHz group-raw fast path | `404 us` | `1726 us` | `4.3x` | append/finalize/msync |
| 40 MHz block-worker PRLE | `404 us` | `2305 us` | `5.7x` | whole block encode, worker split |

The isolated pair-u64 RLE kernel can be much faster than the full product path:

| Kernel Scenario | Avg / Max | 40 MHz Margin |
| --- | ---: | ---: |
| 10 MHz SPI dense, pair-u64 single | `320 / 368 us` | `1.26x` |
| 10 MHz SPI dense, pair-u64 dual/entropy | `201 / 219 us` | `2.01x` |
| 1 MHz SPI sparse, pair-u64 dual/entropy | `156 / 161 us` | `2.59x` |

So the main problem is not simply "RLE compare loop too slow". The production
pipeline around the kernel is currently the larger problem.

USB is also not enough for raw 16-channel 40 MHz live streaming:

| USB Path | Practical Rate |
| --- | ---: |
| Single LA IN endpoint, internal DMA | about `36.4 MB/s` |
| Dual LA IN endpoint, internal DMA | about `41.0 MB/s` |
| Single LA IN endpoint, PSRAM synced | about `20.4 MB/s` |
| Dual LA IN endpoint, PSRAM synced | about `40.6 MB/s` |

Even the good dual-IN result is about half of the 80 MB/s raw 40 MHz x16 input.
That makes bounded capture mandatory for high-entropy data.

## Current Main Bottlenecks

### 1. Product Semantics: Live USB Cannot Be The Primary LA Success Mode

Raw 40 MHz x16 data is about `80 MB/s`. Current measured USB HS LA practical
throughput is about `40 MB/s` with two IN endpoints. Therefore, a design that
requires live raw streaming at full rate cannot meet the product goal on the
current P4 USB path.

The product needs explicit capture result classes:

- `streaming_live`: host drains in real time.
- `bounded_complete`: capture finished and all data is stored.
- `bounded_full`: PSRAM filled; valid data exists up to captured depth.
- `capture_overflow`: data loss or incomplete ownership transition.

This is the highest-level bottleneck because it decides whether the LA is judged
against an impossible raw live-stream target.

### 2. PRLE Full Pipeline Is 5x To 6x Over Realtime At 40 MHz

The full PRLE path spends time in:

- pair worker encode and synchronization
- frame compacting / `memmove`
- append into staging
- staging to PSRAM copy
- PSRAM block finalization and cache sync
- queue scheduling under high ISR load

For realistic waveforms, `total_avg_us` is `2160-2667 us` for a `404 us` block.
That means the raw queue fills even when RLE abort count is zero.

### 3. Frame/Staging/PSRAM Movement Dominates After Group-Raw Fast Path

The group-raw fast path removed pair-lane extraction and compacting for all-RAW
high-entropy blocks, but total time was still `1726 us`. The remaining path
still copies:

1. raw internal PARLIO payload to the frame scratch buffer
2. frame payload into PSRAM/USB staging
3. staging to PSRAM, then cache sync

At 40 MHz group-raw, measured `append_avg_us` was about `868 us`,
`stage_finalize_avg_us` about `530 us`, and `raw_msync_avg_us` about `208 us`.
These numbers are already larger than, or close to, the entire `404 us` block
budget.

### 4. Current Input Layout Is Not Ideal For CPU RLE

The current 16ch/4-sample BitScrambler layout is good for compact raw capture,
but the pair-u64 RLE kernel must gather one byte from every 8-byte group:

```text
pair byte at offsets 0, 8, 16, 24, 32, 40, 48, 56 -> one u64 RLE unit
```

That costs 8 byte loads plus shifts/or operations on RV32 for every pair-u64
unit. Isolated benchmarks show it is still usable, but it is a structural tax
that prevents the encoder from becoming memory-load efficient.

### 5. Dual-Core Worker Utilization Is Not Stable Enough

Block-level PRLE showed inconsistent worker participation. Some runs were
consumed almost entirely by one worker even though two workers existed. Pair
workers are better, but there is still measurable `pair_wait_avg_us` around
`161-194 us` in recent profiles.

This is not the biggest single cost, but it wastes the limited CPU margin.

### 6. Reliability And Resource Pressure Are Still Product Risks

Known reliability issues still matter before calling the LA path product-ready:

- normal LA start can fail with `last_error=0x101`
- some PRLE pattern-source combinations fail at start/control phase
- internal DMA-capable RAM is tight and changes to benchmark buffers can affect
  normal LA startup
- 40 MHz copy-to-PSRAM can make USB control/stop handling unreliable

Performance tuning is only meaningful after start failures report exact stage
and error codes.

## What Is Not The Primary Bottleneck

- Instruction-cache placement of the inner RLE code is not the first issue.
  The hot RLE functions are in IRAM and isolated hot-loop jitter is low.
- Entropy precheck is not the first issue. Recent profiles show about
  `13-15 us` average, small compared with the `404 us` block budget.
- Pair-byte RLE is not a realtime replacement. It compresses sparse signals
  better, but it was about 15x to 25x slower than pair-u64 paths.
- Two-pass exact frame assembly is not currently a win. It is correct, but it
  rescans the block and was slower than the existing compact path on mixed data.

## Breakthrough Directions

### Direction A: Make Bounded Capture The Product Baseline

The first product decision should be:

1. High-rate LA captures into PSRAM as bounded records.
2. USB reads the captured records during capture when possible, and after
   capture when not possible.
3. If compressed or raw data production exceeds USB drain, sampling continues
   until PSRAM is full, then stops cleanly and reports `bounded_full`.

This turns 40 MHz x16 from an impossible live-stream requirement into a
practical capture-depth requirement.

### Direction B: Keep A Raw Bounded Path For High Entropy

For high-entropy traffic, compression is the wrong realtime answer. The product
should prefer:

- direct PARLIO/BitScrambler raw block ownership
- minimum-copy PSRAM storage
- post-capture USB upload
- optional offline compression on the host

The raw bounded path is the safety net that makes the LA predictable.

### Direction C: Remove Copies From Group-Raw And High-Entropy Paths

The most immediate firmware payoff is reducing movement around PSRAM blocks:

1. Write group-raw headers directly into the active PSRAM block stage.
2. Copy raw payload directly into the final block/stage, bypassing
   `s_prle_frame`.
3. Avoid finalizing/cache-syncing every two small frames when possible.
4. Keep PSRAM block size aligned with USB bulk transfer efficiency, but reduce
   cache-sync frequency.

This targets the currently measured `append/finalize/msync` bottleneck.

### Direction D: Redesign PRLE Frame Format Around Literal/Run Segments

The current pair-level choice is too coarse: a whole 2-channel pair becomes RLE
or RAW. Real LA data often has idle regions plus dense bursts.

A better PRLE v2 format should use per-pair segment containers:

- `RUN_U64`: repeated 64-bit pair value plus count
- `LITERAL_U64`: a span of literal pair-u64 words
- optional `RAW_PAIR_BYTES`: direct raw span when that is cheaper

This follows the useful lesson from PackBits/WAH/Roaring-style hybrids: use RLE
only where it helps, and keep dense data as literals/raw. It also avoids
emitting many 9-byte single-run records for active bursts.

### Direction E: Change Or Assist The Capture Layout

The biggest CPU-only structural tax is the strided gather from the current
16ch/4-sample group layout. A real breakthrough would make the captured data
layout match the encoder:

- contiguous pair-u64 lanes, or
- per-pair contiguous blocks, or
- a hardware-assisted reorder before CPU RLE

Candidates to investigate:

- BitScrambler program variants
- PPA/DMA2D block transform
- GP-SPI/QSPI/OSPI capture paths where the incoming lane layout is naturally
  closer to the compression unit
- a small FPGA/CPLD/compression front-end if P4 CPU cannot keep up

This is likely the largest long-term performance lever.

### Direction F: Treat USB As Drain, Not Capture Clock

USB should drain ready blocks. It should not define whether acquisition is
successful.

For product USB design:

- reserve dual LA IN endpoints if live or fast readout is enabled
- keep DAP and bridge endpoints independent
- expose capture status and backlog so the host can know if it is live,
  bounded, or post-capture upload
- do not let bridge or DAP traffic silently starve LA capture ownership

The current dual-IN result near `40 MB/s` is useful, but it is still below raw
40 MHz x16.

## Recommended Execution Order

1. Stabilize `bounded raw capture` as the guaranteed high-rate baseline:
   PARLIO no-gap receive, PSRAM ownership, clean stop on target/full, post-read.
2. Add structured LA start/error stage reporting and fix normal LA `0x101`
   reliability before more performance claims.
3. Add a capture governor:
   low entropy uses PRLE, high entropy uses raw bounded, backlog forces raw or
   bounded-full behavior.
4. Optimize group-raw append/finalize/cache-sync first, because current
   measurements show it dominates after removing pair extraction.
5. Add benchmark-only PRLE v2 literal/run segment codec and host decoder.
6. Investigate capture layout changes that remove the strided pair-u64 gather.
7. Only after the bounded path is solid, optimize live streaming with dual LA IN
   endpoints and production block ownership.

## Updated Near-Term Plan - 2026-06-19

The 16-channel counter source issue found on the local board was fixed by
keeping the dynamic PARLIO TX counter payload in internal DMA RAM. The local
validation now shows all 16 LA channels moving for D0 counter frequencies of
1/5/10/20 MHz with LA sample rate at 2x the counter frequency. This proves the
HB LA receive path and channel mapping are usable again, but binary counters
still have ambiguous samples around multi-bit transitions.

The next task is therefore the sample-continuity validation step:

1. Add a `gray16` validation command for HB LA raw-buffer capture.
   The host should start the existing hardware pattern source in Gray-code
   mode, capture with direct PSRAM raw-buffer mode, read back the capture, decode
   Gray to binary, and check that the sequence increments by one modulo 16 bits.
   The command should emit `.raw`, `.sr`, `.dsl`, and a JSON/text summary under
   `capture/`.
2. Validate 1/5/10/20 MHz counter rates with LA sampling at 2x.
   Pass criteria are `rx_overflow=0`, `edata_out_of_range=0`, bounded capture
   completion, all 16 channels present, and no missing/duplicate/illegal Gray
   transitions after the defined initial discard window.
3. After Gray validation passes, use `D15/LA15` as a coarse trigger input.
   Reuse the direct raw-buffer path, record trigger timestamp and byte snapshot,
   stop after a configured post-trigger sample count, and verify the captured
   window using the Gray/counter source. This is still a coarse trigger test,
   not final sample-accurate trigger search.
4. Then implement the bounded capture governor as product behavior.
   The product-visible result classes should distinguish `streaming_live`,
   `bounded_complete`, `bounded_full`, and `capture_overflow`. High-entropy input
   should use raw bounded capture and stop cleanly when PSRAM fills instead of
   reporting a failed live stream.
5. Keep `2ch-pair u64 RLE` as the current PRLE baseline and validate mixed
   RAW/RLE behavior against sparse, mixed, and dense deterministic patterns.
   The report must include RLE/raw ratio, compression ratio, USB drain rate,
   PSRAM backlog, and final capture result class.
6. Only after the validation and governor semantics are stable, continue PRLE
   performance optimization. The first targets are measured hot-path stages:
   pair extraction, RLE emit, group-raw append/finalize, cache sync, and USB
   drain scheduling.
7. Protocol decoder tests are PC-side follow-up work. They should not block the
   LA acquisition path unless the acquisition data format changes.

## Practical Product Position

The current evidence supports this product claim:

- ESP32-P4 can observe 16-channel 40 MHz input at the PARLIO front end.
- It can stream moderate-rate LA data and can drain PSRAM at about `40 MB/s`
  with two IN endpoints on the tested host.
- It cannot yet guarantee realtime compression and USB streaming of arbitrary
  16-channel 40 MHz signals.

The break point is to make LA a bounded acquisition system first, with adaptive
compression as an accelerator, not as a required realtime dependency.
