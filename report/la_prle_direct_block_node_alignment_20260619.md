# LA PRLE direct block node alignment fix

Date: 2026-06-19

Base commit: `67f1e07 la: validate decoded prle continuity`

## Goal

Fix the decoded PRLE continuity failure seen on the product path:

- PARLIO RX + BitScrambler
- direct internal block mode
- dual-worker pair u64 PRLE encoder
- PRLE frames in PSRAM block ring
- USB stream to host
- host decode and Gray/counter continuity validation

Normal LA streaming, RLE policy, RAW pack kernels, BitScrambler program, and USB aggregation policy were not changed.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Root cause

The previous direct PRLE block size was `32320` bytes. Current PARLIO/GDMA partial callback blocks are about `4032` bytes:

```text
32320 % 4032 = 64
```

This means every direct PRLE block boundary slid by 64 bytes relative to the PARLIO/GDMA partial node boundary. Host frame-level diagnostics showed decoded data jumping between valid Gray-code segments rather than random bit corruption. Typical bad offsets matched node-tail lengths, such as `3968 = 4032 - 64` bytes.

Control test with direct raw-buffer validation at 2.5 MHz passed with no Gray/counter errors, so the waveform source and raw PARLIO capture were good. The issue was in PRLE direct-block boundary handling.

## Fix

Changed the PRLE direct block size:

```text
old: 32320 bytes
new: 32256 bytes = 8 * 4032 bytes
```

The default direct payload changed accordingly:

```text
old: 32320 * 6 = 193920 bytes
new: 32256 * 6 = 193536 bytes
```

Host-side payload validation was updated to use the new alignment. The old `193920` value remains accepted as a compatibility alias and is mapped to the new default payload size.

The host decoder now prints frame mapping and annotates continuity errors with PRLE frame/block metadata. A diagnostic `--prle-force-group-raw` option was added but is disabled by default. It is only useful for diagnostics; current 16 KB PSRAM block payload cannot hold a full 32 KB group-raw frame.

## Before

Using the old `32320` byte block size at 2.5 MHz Gray16:

| Field | Result |
| --- | --- |
| PRLE direct block | 32320 bytes |
| Frame sample count | 16160 samples |
| `raw_overflow` | 0 |
| `encode_overflow` | 0 |
| `psram_overflow` | 0 |
| Continuity | failed |
| Bad samples | 6 |
| Example bad positions | 16160, 18144, 34304, 34336, 50496, 52480 |

The decoded stream consisted of internally valid Gray-code regions, but regions appeared in the wrong phase/order at block/node boundary positions.

## After

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind gray16 --base-hz 2500000 --timeout-ms 10000 --quiet

code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge pos \
  --sample-rate 2500000 --active-channels 16 \
  --target-bytes 131072 --payload-bytes 64512 \
  --psram-buffer-bytes 31457280 \
  --stream-usb --stream-ep-count 2 \
  --stream-chunk-size 65024 --stream-timeout-ms 1000 \
  --stream-drain-seconds 1 --no-active-status-poll \
  --validate-prle-continuity --counter-kind gray16 --discard-samples 512 \
  --prle-output capture/prle_node_align_20260619/prle_mixed_pos_2p5m.bin \
  --timeout-ms 10000 --quiet
```

Result:

| Field | Result |
| --- | --- |
| PRLE direct block | 32256 bytes |
| Direct payload | 64512 bytes, 2 blocks |
| Frame count | 4 |
| Frame sample count | 16128 samples each |
| Decoded samples | 64512 |
| `raw_overflow` | 0 |
| `encode_overflow` | 0 |
| `psram_overflow` | 0 |
| `direct_edata_out_of_range_count` | 0 |
| `sequence_errors` | 0 |
| `sorted_sequence_errors` | 0 |
| Continuity | pass |
| `bad` / `duplicates` / `jumps` | 0 / 0 / 0 |
| `gray_hamming_bad` | 0 |

Frame map after the fix:

```text
seq=4 samples=0-16128
seq=5 samples=16128-32256
seq=6 samples=32256-48384
seq=7 samples=48384-64512
```

Performance at 2.5 MHz:

| Field | Result |
| --- | --- |
| Partial block min/avg/max | 4025 / 4031 / 4032 B |
| Encode avg/max | 557 / 580 us |
| Total avg/max | 757 / 1149 us |
| Block interval | 6451 us |
| `hot_total_over_interval_x1000` | 117 |
| `hot_encode_over_interval_x1000` | 86 |

Output PRLE file:

```text
capture/prle_node_align_20260619/hb_prle_mixed_pos_2p5m.bin
```

## Build and flash

Build passed:

```text
hbprobe.bin size: 0x908f0 bytes
smallest app partition: 0x100000 bytes
free: 0x6f710 bytes (44%)
```

Flash through the macOS USB Serial/JTAG workflow passed and the device returned to application mode.

## Remaining work

- Repeat the same decoded PRLE continuity validation at 10 MHz, 20 MHz, and 40 MHz.
- Keep the direct PRLE block size aligned to the actual PARLIO/GDMA partial node size if the node size is changed later.
- Decide whether to keep or hide `--prle-force-group-raw`; it is diagnostic-only under the current 16 KB PSRAM stream block payload.
- Continue product-path validation with mixed RAW/RLE frames, 30 MB PSRAM ring, and PC-side trigger/search.

