# LA product capture CLI/API consolidation - 2026-06-19

Base commit: `9765248 tools: add la product failure guidance`

## Goal

Make the current bounded LA product path easier to call from CLI/HBView without
requiring users to know the benchmark-only PRLE/raw-buffer knobs.

This patch does not change firmware, PRLE encode hot paths, BitScrambler, USB
aggregation, or host frame protocol.

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Changes

Added a product storage default:

```python
LA_PRODUCT_DEFAULT_STORAGE_BYTES = 30 * 1024 * 1024
```

Added `--product-storage-bytes`, defaulting to 30 MiB. It is used by product
capture paths to raise:

- PRLE PSRAM ring size for low-entropy PRLE capture
- PRLE entropy probe PSRAM ring size

Direct raw-buffer payload size remains controlled by `--payload-bytes`. The
current direct raw-buffer implementation mounts one app-owned DMA payload, so it
must not silently become a 30 MiB monolithic DMA transaction until segmented
direct DMA is implemented.

Benchmark commands keep their existing explicit buffer controls.

Added a clearer product command:

```bash
hbprobe_bulk.py la-product-capture ...
```

It uses the same product governor as `la-capture` / `la-capture-auto`, but
prints product storage, active channel count, pair policy, and trigger mode
before capture.

Extended product summary JSON with:

- `pair_policy.active_pairs`
- `pair_policy.raw_mask`
- `pair_policy.mix_mask`
- `pair_policy.text`
- `product_storage_bytes`

The summary command name now follows the actual entry point, so
`la-product-capture` results are not mislabeled as `la-capture-auto`.

## Product behavior

The intended default remains:

- low entropy: PRLE PSRAM bounded capture/readout
- high entropy: direct PSRAM raw-buffer bounded capture
- trigger: PC-side window search, any channel
- failure guidance: product summary tells the user whether to lower sample
  rate, reduce channels, force high-activity pairs to RAW, or treat the capture
  as bounded-full valid data.

Pair policy remains product-visible as `mix` or `raw` per 2-channel pair.
There is still no product-visible RLE-only mode.

## Verification

Host-only checks:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
code/hbprobe/tools/hbprobe_bulk.py --help | rg "la-product-capture|product-storage"
```

Function-level smoke:

```text
la-product-cli-smoke: ok la-product-capture 31457280 0:mix,1:raw,2:mix,3:raw
```

No hardware capture was run for this patch because the change is CLI/API
plumbing only.

## Next work

1. Run `la-product-capture` on the current two-board setup with:
   - 20 MHz external walking/counter source
   - 40 MHz external walking/counter source
   - at least one high-entropy/raw-buffer case
2. Add a stable HBView import contract document for the product summary JSON.
3. Add PRLE decoded sample-continuity validation into product capture by
   default when output is requested.
