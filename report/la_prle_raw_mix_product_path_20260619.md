# LA PRLE raw/mix product path fix - 2026-06-19

## Goal

Keep the existing PRLE architecture and make high-entropy RAW data stay inside
the PRLE path:

```text
PARLIO RX -> BitScrambler -> internal direct block -> PRLE raw/mix frame
-> PSRAM block ring -> LA EP IN
```

The direct raw-buffer path remains available as an explicit diagnostic mode, but
the product capture governor should not automatically bypass PRLE.

## Base

Base local commit before this patch:

```text
ce5b445 docs: record prle all-raw high entropy failure
```

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_prle_raw_mix_product_path_20260619.md`

## Firmware change

The prior failure was not a PRLE architecture issue. It was a capacity mismatch:

- PRLE input raw direct block: `32256B`
- current PRLE PSRAM block payload before this patch: `16384B`
- full group-raw PRLE frame: `32256B + 48B = 32304B`

The 16KiB PSRAM block forced the direct output stage down to 16KiB, so all-RAW
PRLE failed with `encode_overflow`.

This patch:

- restores `HBPROBE_LA_PRLE_PSRAM_BLOCK_BYTES` to `65024B`
- changes `HBPROBE_LA_PRLE_ZC_FRAME_BYTES` from fixed `32KiB` to a computed
  maximum per-pair RAW frame size
- keeps the frame/stage capacity tight enough for existing 32KiB static fallback
  storage:

```text
ZC block bytes: 32256
max per-pair RAW frame: 32400
direct output stage bytes: 64 + 32400 = 32464
PSRAM block bytes: 65024
PSRAM block payload: 64960
```

No PARLIO mode, BitScrambler program, RLE algorithm, PRLE frame protocol, or USB
endpoint layout was changed.

## Host change

`la-product-capture` / product-auto capture now always selects:

```text
selected_mode=block-worker-prle-usb-stream
```

even when the entropy probe reports high entropy or mixed RAW frames. The entropy
probe remains in the summary for diagnostics. A soft LA cleanup is now inserted
between entropy probe and the final product capture to avoid stale PRLE/USB
state causing a second-start EP0 pipe error.

## Tests

Build:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
PASS
hbprobe.bin size: 0x90b50
app partition free: 0x6f4b0 bytes
```

Flash:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
PASS
```

### 40MHz counter16, all pair RAW

Command used `direct-internal-block`, external RX clock on GPIO16, negative
sample edge, `--pair-policy raw,raw,raw,raw,raw,raw,raw,raw`.

Result:

| Field | Value |
| --- | ---: |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| frame_count | 12 |
| raw_frame_count | 12 |
| rle_frame_count | 0 |
| last_raw_mask | `0xff` |
| last_frame_bytes | 32304 |
| psram_block_bytes | 65024 |
| psram_block_payload_bytes | 64960 |
| usb_stream_submit/complete | 12 / 12 |
| trigger result | PASS |

Artifacts:

- `capture/prle_capacity_20260619/allraw_counter16_40m_400k.json`
- `capture/prle_capacity_20260619/hb_allraw_counter16_40m_400k.sr`
- `capture/prle_capacity_20260619/hb_allraw_counter16_40m_400k.dsl`

### 40MHz counter16, automatic raw/mix

Result:

| Field | Value |
| --- | ---: |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| frame_count | 12 |
| rle_frame_count | 12 |
| raw_frame_count | 12 |
| last_rle_mask | `0xf3` |
| last_raw_mask | `0x0c` |
| frame avg/max | 9825 / 10101 B |
| trigger result | PASS |

### 40MHz walking16, low entropy PRLE

Result:

| Field | Value |
| --- | ---: |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| frame_count | 12 |
| rle_frame_count | 12 |
| raw_frame_count | 0 |
| last_rle_mask | `0xff` |
| last_raw_mask | `0x00` |
| last_frame_bytes | 224 |
| trigger result | PASS |

### Product governor high-entropy path

`la-product-capture` with 40MHz `counter16` now keeps the product path on PRLE:

```text
entropy-probe: high_entropy=1 reason=mixed-raw-frame
entropy-decision: mode=block-worker-prle-usb-stream reason=prle-product-path-high-entropy
capture-governor-result: class=streaming_live selected_mode=block-worker-prle-usb-stream
```

Result:

| Field | Value |
| --- | ---: |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| frame_count | 12 |
| rle_frame_count | 12 |
| raw_frame_count | 12 |
| last_rle_mask | `0xf3` |
| last_raw_mask | `0x0c` |
| result_class | `streaming_live` |

Artifact:

- `capture/prle_capacity_20260619/product_counter16_40m_400k_retry.json`

### 5MHz product path regression

`la-capture` currently routes to product-auto by default. A 5MHz / 0.3s product
path regression passed:

| Field | Value |
| --- | ---: |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| frame_count | 93 |
| usb_stream_submit/complete | 93 / 93 |
| result_class | `streaming_live` |

## Notes

- The all-RAW failure is fixed without changing PRLE architecture.
- Direct raw-buffer mode is still useful for isolated raw-memory diagnostics, but
  it is no longer the automatic product path for high entropy.
- The automatic raw/mix 40MHz `counter16` path still has limited realtime margin:
  measured `encode_avg` is about 670-730us while the block interval is about
  403us. The short bounded capture passes because the internal block queue absorbs
  the burst. Longer product captures should rely on PSRAM bounded-full stop and
  user guidance: reduce sample rate, reduce active pairs, or force more pairs RAW.

## Next work

1. Keep PRLE as the product LA path and add UI/CLI controls for per-pair
   `raw|mix` policy.
2. Improve PRLE encoder headroom for mixed high-activity signals; first target is
   reducing per-pair RLE emit cost or making more pairs raw based on observed
   pressure.
3. Validate bounded-full behavior with 30MiB PRLE ring on longer captures and
   confirm saved-data upload remains ordered by block sequence.
4. Keep direct raw-buffer segmented capture as a separate diagnostic/fallback
   feature, not the default LA product path.
