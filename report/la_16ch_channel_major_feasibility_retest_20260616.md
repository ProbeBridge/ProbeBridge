# 16ch Channel-Major Feasibility Retest - 2026-06-16

## Scope

Retest whether 16ch channel-major RLE is feasible after the recent hot-code
optimizations.

No firmware code was changed in this task. This is a benchmark/report-only
commit.

## Test Setup

Command shape:

```text
/opt/homebrew/bin/python3 code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --word-bits 64 \
  --word-buffer-bytes 32768 \
  --word-iterations 100 \
  --sample-rate-hz 40000000 \
  --spi-clock-hz 10000000 \
  --active-channels 16 \
  --quiet
```

Synthetic waveform:

- 16ch, 16x4 BitScrambler layout
- SPI-dense scenario
- 32KB raw block
- 16384 samples per block
- 40MHz x 16ch raw rate: 80MB/s
- Real-time window per 32KB block: about 410us

The first attempt accidentally launched three benchmark commands in parallel
against the same USB device, which caused vendor-command configuration races.
The valid results below are from sequential runs.

## Results

| Path | Meaning | Avg us / 32KB | Max us / 32KB | Real-time at 40MHz? |
| --- | --- | ---: | ---: | --- |
| `cpu-channel-major-pack` | CPU materializes true channel-major buffer, then scans/RLE | 1084 | 1108 | No |
| `channel-major-direct` | Same materialized channel-major style path in current bench | 1085 | 1134 | No |
| `group-word-direct-dual-entropy` | Per-channel u64 scan directly from 16x4 layout, dual-core, no materialized channel-major buffer | 330 | 339 | Yes |
| `pair-word-direct-dual-entropy` | 2-channel-pair u64 RLE directly from 16x4 layout, dual-core | 205 | 229 | Yes |

Detailed valid command outputs:

```text
cpu-channel-major-pack:
  scan_avg_us=1084
  scan_max_us=1108
  copy_avg_us=717
  rle_only_avg_us=367
  block_interval_us=410
  realtime_margin_x1000=378

group-word-direct-dual-entropy:
  scan_avg_us=330
  scan_max_us=339
  block_interval_us=410
  realtime_margin_x1000=1242

pair-word-direct-dual-entropy:
  scan_avg_us=205
  scan_max_us=229
  block_interval_us=410
  realtime_margin_x1000=2000
```

## Interpretation

True materialized 16ch channel-major is still not feasible at 40MHz:

```text
CPU pack cost alone: about 717us / 32KB
RLE scan after pack: about 367us / 32KB
Total: about 1084us / 32KB
40MHz real-time window: about 410us / 32KB
```

The optimized result that is feasible is not a full materialized
channel-major intermediate buffer. It is a direct scanner that preserves
per-channel semantics while reading the current 16x4 group layout.

The best current path remains 2-channel pair u64 RLE:

```text
pair-word-direct-dual-entropy: about 205us / 32KB
```

This has enough headroom for 40MHz x 16ch PRLE before PSRAM/USB staging overhead.

## Product Decision

For the next implementation step:

1. Keep `pair-word-direct-dual-entropy` as the performance baseline.
2. Keep `group-word-direct-dual-entropy` as the closer-to-channel-major semantic
   reference path.
3. Do not materialize a full 16ch channel-major buffer in the hot path unless
   the front-end/BitScrambler/DMA can generate it directly.
4. If a future FPGA or different BitScrambler program can output true
   channel-major directly, RLE-only cost around 367us/32KB suggests it could be
   feasible, but CPU repacking is not.
