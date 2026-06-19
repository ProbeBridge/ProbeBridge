# LA Product PRLE 30MB External-Clock Smoke

Date: 2026-06-19

Base commit: `299d27f la: use larger raw buffer nodes in product capture`

## Scope

This is a product-path validation report. No firmware or protocol changes were
made in this step.

The goal was to confirm that `la-capture` product-auto:

- uses the low-entropy PRLE path when entropy probe says RLE is useful,
- promotes the PRLE PSRAM ring to the product default of at least 30MB,
- streams finalized PRLE blocks over two LA IN endpoints,
- avoids front-end/encoder/storage overflow on the local external-clock setup.

## Setup

TX board:

```text
code/esp32p4_tb
serial-bound port: /dev/cu.usbmodem101
USB Serial/JTAG serial: 30:ED:A0:E3:10:EF
```

TX command:

```text
walking16 40000000 1 1
```

Wiring:

```text
TX GPIO17 -> HB LA GPIO16 external RX clock
TX data GPIO26..33,20,21,22,6,13,14,15,12 -> HB LA GPIO39..50,52..54,11
```

HB LA sampling:

```text
rx_clock=external
rx_clk_gpio=16
rx_sample_edge=neg
sample_rate=40000000
```

## Command

```text
code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 \
  --seconds 0.02 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --entropy-probe-bytes 65536 \
  --stream-drain-seconds 1 \
  --summary-json capture/hb_product_walking16_40m_prle30m_smoke_20260619.json \
  --timeout-ms 10000 \
  --quiet
```

## Result

Entropy probe:

```text
decision_reason=rle-useful
high_entropy=0
ratio_x1000=144000
raw_overflow=0
encode_overflow=0
psram_overflow=0
```

Product path selected:

```text
selected_mode=block-worker-prle-usb-stream
result_class=streaming_live
```

Key firmware counters:

| Field | Value |
| --- | ---: |
| psram_buffer_bytes | 31457280 |
| psram_block_bytes | 16448 |
| psram_block_count | 1912 |
| frame_count | 49 |
| rle_frame_count | 49 |
| raw_frame_count | 0 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_overwrite_risk_count | 0 |
| direct_edata_out_of_range_count | 0 |
| usb_stream_ep_count | 2 |
| usb_stream_submit_count | 49 |
| usb_stream_complete_count | 49 |
| usb_stream_xfer_fail_count | 0 |
| usb_stream_stale_complete_count | 0 |
| psram_block_header_error_count | 0 |
| psram_block_overflow_count | 0 |

Worker timing:

| Field | Value |
| --- | ---: |
| hot_block_interval_us | 403 |
| direct_block_worker0_encode_avg_us | 490 |
| direct_block_worker1_encode_avg_us | 604 |
| encode_avg_us | 536 |
| encode_max_us | 863 |

The two workers process alternating full blocks. Individual worker encode times
can exceed the 403us block interval, but the short low-entropy run completed
without overwrite or encode overflow.

USB host readback:

```text
blocks=49
sequence_errors=7
sorted_sequence_errors=0
duplicates=0
```

`sequence_errors` is expected with two EP IN reads because blocks may arrive out
of endpoint order. `sorted_sequence_errors=0` confirms sequence continuity after
PC-side reordering.

## Conclusion

The current product `la-capture` path does use the 30MB PRLE PSRAM ring for
low-entropy external-clock capture and can complete a 40MHz walking16 smoke
without raw, encode, PSRAM, or USB stream overflow.

This confirms the product default direction:

```text
low entropy -> PRLE PSRAM ring >= 30MB -> two EP IN stream/readout
high entropy -> direct PSRAM raw-buffer bounded capture
```

## Remaining Work

- Continue sample-continuity validation on decoded PRLE output, not only block
  sequence continuity.
- Keep exposing per-pair `RAW/MIX` control to reduce encoder load on dense
  inputs.
- Longer captures should test bounded-full handling with the 30MB PRLE ring.
