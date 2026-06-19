# LA product capture soft-cleanup smoke - 2026-06-19

Base commit: `324bf2c tools: consolidate la product capture cli`

## Goal

Verify the new product capture entry can be run repeatedly without requiring a
manual reset, and validate both product governor branches:

- low-entropy PRLE PSRAM capture
- high-entropy direct raw-buffer bounded capture

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_product_capture_cli_api_20260619.md`

## Code change

`la_capture_auto()` now performs LA soft cleanup before starting the entropy
probe unless `--no-la-soft-cleanup` is explicitly passed:

```text
ctrl_la_reset()
sleep(--la-soft-cleanup-settle-seconds, default 50 ms)
```

This releases stale PRLE PSRAM rings and raw/direct capture state. It is not a
full MCU reset and matches the product requirement that users should not have to
power-cycle or reboot before each capture.

## Raw-buffer storage correction

The product storage default remains 30 MiB for PRLE ring/probe. Direct
raw-buffer payload is not automatically raised to 30 MiB, because the current
direct raw path still mounts one monolithic DMA payload. A 30 MiB direct payload
attempt created about 7682 descriptors and failed at setup stage 3 with
`ESP_ERR_INVALID_SIZE`/`0x106`.

Direct raw-buffer product depth remains controlled by `--payload-bytes` until a
segmented direct-PSRAM payload ring is implemented.

## Tests

Syntax:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

### 20 MHz walking16, PRLE branch

TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern walking16 --frequency-hz 20000000
```

Product command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate 20000000 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --seconds 0.01 \
  --entropy-probe-bytes 262144 \
  --summary-json capture/product_capture_20m_walking16_20260619.json \
  --output capture/product_capture_20m_walking16_20260619.raw \
  --sr-output capture/product_capture_20m_walking16_20260619.sr \
  --trigger pc --trigger-channel 0 --edge rising \
  --pre-samples 32 --post-samples 128 \
  --stream-drain-seconds 3 --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
| --- | --- |
| selected mode | `block-worker-prle-usb-stream` |
| result class | `streaming_live` |
| PRLE PSRAM ring | 31,457,280 bytes |
| frames | 12 |
| rle/raw frames | 12 / 0 |
| raw/encode/psram overflow | 0 / 0 / 0 |
| USB submit/complete | 12 / 12 |
| frame sequence errors | 0 |
| PC trigger | CH0 rising at sample 14 |

### 40 MHz walking16, PRLE branch

TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern walking16 --frequency-hz 40000000
```

Result:

| Field | Value |
| --- | --- |
| selected mode | `block-worker-prle-usb-stream` |
| result class | `streaming_live` |
| PRLE PSRAM ring | 31,457,280 bytes |
| frames | 12 |
| rle/raw frames | 12 / 0 |
| raw/encode/psram overflow | 0 / 0 / 0 |
| USB submit/complete | 12 / 12 |
| sorted sequence errors | 0 |
| frame sequence errors | 0 |
| PC trigger | CH0 rising at sample 7 |

The unsorted host arrival order reported `sequence_errors=11`, but
`sorted_sequence_errors=0`; this is expected with two IN endpoints and host-side
reassembly by block sequence.

### 40 MHz counter16, high-entropy raw-buffer branch

TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000
```

Result:

| Field | Value |
| --- | --- |
| entropy decision | `mixed-raw-frame`, high entropy |
| selected mode | `direct-psram-raw-buffer` |
| result class | `bounded_complete` |
| payload bytes | 4,194,304 |
| target bytes | 400,000 |
| captured/readback bytes | 401,273 / 401,272 |
| rx overflow | 0 |
| edata out of range | 0 |
| descriptor wraps | 0 |
| callback-window rate | 72,555,433 B/s |
| PC trigger | CH0 rising at sample 1 |

## Conclusion

The product entry now handles stale LA state with soft cleanup and can select
both PRLE and raw-buffer branches correctly on the current two-board setup.

The 30 MiB default is valid for PRLE fixed-block PSRAM ring use. It is not yet
valid for direct raw-buffer as one monolithic DMA payload; segmented direct
PSRAM raw capture is the next required work item for deeper high-entropy raw
captures.

## Next work

1. Add segmented direct raw-buffer storage so high-entropy raw capture can use
   most PSRAM without a huge monolithic descriptor list.
2. Make PRLE decoded sample-continuity validation a product capture option or
   default when `.sr` output is requested.
3. Document the HBView JSON import contract around `hb_la_product_summary`.
