# LA PRLE Direct-Internal-Block Product Baseline

Date: 2026-06-19
Base commit: `339b8a0 la: add prle force rle validation switch`

## Goal

Re-check the current 40 MHz x 16ch PRLE product baseline on the local product
wiring after the recent pin/profile and session-cleanup work.

This task does not change code.

## Setup

Host log:

- `capture/prle_block_product_baseline_20260619/counter8clk_40m_1s_fakeusb.log`

Command shape:

```text
la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000
la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge pos \
  --sample-rate 40000000 \
  --active-channels 16 \
  --seconds 1 \
  --payload-bytes 193920 \
  --psram-buffer-bytes 8388608 \
  --fake-usb-stream \
  --stream-ep-count 2 \
  --no-active-status-poll
```

Note: `counter8clk` reports its current recommended routing as a J1 loopback
profile. The actual local validation uses the current local product wiring and
`GPIO17 -> GPIO16` external RX clock path from the previous validation flow.

## Result

| Metric | Value |
| --- | ---: |
| sample rate | 40 MHz |
| target bytes | 80,000,000 |
| observed bytes | 80,325,305 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| late_callback_count | 0 |
| direct_completed_blocks | 2475 |
| direct_encoded_blocks | 2475 |
| raw_queue_high_watermark | 4 / 5 |
| frame_count | 2475 |
| rle_frame_count | 2475 |
| raw_frame_count | 2475 |
| last_rle_mask | 0x00f3 |
| last_raw_mask | 0x000c |
| frame bytes min/avg/max | 8284 / 8284 / 8284 |
| compression ratio x1000 | 3901 |
| encode avg/max | 472 / 948 us |
| total avg/max | 527 / 1254 us |
| fake USB completed | 160,934,400 bytes |
| fake USB rate | 127.926 MB/s |

Worker balance:

| Worker | Routed | Consumed | Blocks | Total avg/max | Encode avg/max | Queue HWM |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| worker0 | 1238 | 1238 | 1238 | 552 / 1076 us | 498 / 846 us | 2 |
| worker1 | 1237 | 1237 | 1237 | 701 / 1254 us | 629 / 948 us | 2 |

## Interpretation

The current code already uses per-worker PRLE block queues
(`HBPROBE_LA_PRLE_BLOCK_SHARED_QUEUE=0`). The old shared-queue imbalance
reported on 2026-06-18 is no longer the active problem. Current routing is
balanced at 1238 / 1237 blocks.

Even though per-block `total_avg_us` is greater than the 40 MHz block interval
of about 404 us, the two-worker pipeline sustains the full one-second run with
zero raw, encode, and PSRAM overflow. The pipeline throughput, not single-block
latency, is the relevant pass/fail metric for this mode.

The fake USB consumer drained fixed PRLE PSRAM blocks at about 128 MB/s, so USB
is not part of this baseline bottleneck.

## Product Implication

The current direct-internal-block path is the product baseline for 40 MHz x 16ch
low/mixed-entropy PRLE capture. It is materially stronger than
direct-internal-pair for 40 MHz.

Remaining product work should focus on:

- validating real 2-EP USB transfer with the same fixed PSRAM block stream
- preserving sequence headers and host reordering in real USB mode
- keeping direct raw-buffer bounded capture for high-entropy data
- adding product-level selection around PRLE vs raw-buffer based on entropy and
  result class
