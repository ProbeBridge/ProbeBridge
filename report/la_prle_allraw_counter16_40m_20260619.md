# PRLE all-RAW counter16 40 MHz test - 2026-06-19

## Goal

Check whether the LA product path can stay on one PRLE pipeline for high-entropy
data by forcing every 2-channel pair to RAW:

```text
pair0..pair7 = raw
```

If this passed, the product governor could avoid switching to the separate
direct raw-buffer path for high-entropy input.

## Setup

TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000
```

HB LA:

```text
rx_clock=external
rx_clk_gpio=16
rx_sample_edge=neg
sample_rate=40 MHz
```

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --payload-bytes 193536 \
  --sample-rate 40000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes 400000 \
  --psram-buffer-bytes 31457280 \
  --stream-usb --stream-ep-count 2 \
  --pair-policy raw,raw,raw,raw,raw,raw,raw,raw \
  --summary-json capture/prle_allraw_40m_counter16_400k_20260619.json \
  --prle-output capture/prle_allraw_40m_counter16_400k_20260619.prle \
  --sr-output capture/prle_allraw_40m_counter16_400k_20260619.sr \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --stream-drain-seconds 3 --timeout-ms 10000 --quiet
```

## Result

The test failed before writing any PRLE frame:

| Field | Value |
| --- | ---: |
| result_class | `capture_overflow` |
| pair_policy_raw_mask | `0xff` |
| pair_policy_mix_mask | `0x00` |
| raw_overflow | 0 |
| encode_overflow | 12 |
| psram_overflow | 0 |
| frame_count | 0 |
| rle_frame_count | 0 |
| raw_frame_count | 0 |
| psram_block_finalized_count | 0 |
| usb_stream_submit/complete | 0 / 0 |
| direct_completed_blocks | 12 |
| direct_encoded_blocks | 12 |
| raw_queue_high_watermark | 2 / 5 |

The front-end and direct internal capture did not overflow. The failure is in
PRLE frame/block encoding.

## Root Cause

Current code defines the PRLE fixed PSRAM block as:

```c
#define HBPROBE_LA_PRLE_PSRAM_BLOCK_BYTES \
    (HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES + (16U * 1024U))
```

That yields:

```text
psram_block_bytes = 16448
psram_block_payload_bytes = 16384
```

A full-RAW 16ch direct PRLE frame for one 32,256-byte raw block is about
32 KiB plus headers. That cannot fit into the current 16 KiB block payload.

Older work explicitly optimized for this case with a 65,024-byte block:

```text
block bytes: 65024
block header: 64
payload bytes: 64960
direct raw block: about 32320 bytes
full-RAW frame: about 32464 bytes
two RAW frames fit in one block
```

See:

- `report/la_prle_raw_frame_block_size_20260617.md`
- `report/la_prle_group_raw_fast_path_20260617.md`

Therefore the current all-RAW PRLE failure is not proof that a unified
PRLE raw/mix product path is wrong. It shows the current block geometry no
longer supports full-RAW PRLE frames.

## Product Implication

Conceptually, the simple model is still preferable:

```text
PARLIO RX -> BitScrambler -> internal block -> PRLE PSRAM ring
pair mask: raw or mix per 2-channel pair
```

But the implementation must first restore or replace a block format that can
carry full-RAW pair payloads.

Until then, the separate direct raw-buffer path is still needed as a working
high-entropy fallback.

## Recommended Next Patch

Do not change the product governor yet.

First restore a PRLE block geometry that supports high-entropy RAW frames:

1. Re-evaluate why the current code uses 16 KiB PRLE PSRAM blocks.
2. Restore 65,024-byte PRLE PSRAM blocks if the current staging/USB path can
   still support them.
3. If the current writer/staging design cannot hold a 65 KiB block directly,
   implement frame splitting or multi-stage block assembly explicitly.
4. Retest:
   - 40 MHz counter16, all pair RAW
   - 40 MHz counter16, probe-selected RAW mask
   - 40 MHz walking16, all MIX
5. Only after all-RAW PRLE passes should the product governor prefer PRLE
   raw/mix over direct raw-buffer for high-entropy input.
