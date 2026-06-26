# HBProbe Submitted-Block Boundary Debug - 2026-06-27

## Scope

Add a debug-only path to inspect product LA raw blocks at the same boundary where
the product input code would submit them to the encoder.

Constraints followed:

- The new PC validation script is standalone and does not import or call
  `hbprobe_bulk.py`.
- No offset, pair rotation, bit rotation, or discard compensation was added.
- Offset scores in the script are diagnostic only. Pass/fail uses the natural
  offset-0 group-major decode.
- Product encoder, PRLE output format, and host PRLE decode were not changed.

## Code Changes

Device side:

- Added LA vendor requests:
  - `HBPROBE_REQ_LA_SUBMIT_DEBUG_CONFIG`
  - `HBPROBE_REQ_LA_SUBMIT_DEBUG_START`
  - `HBPROBE_REQ_LA_SUBMIT_DEBUG_INFO`
  - `HBPROBE_REQ_LA_SUBMIT_DEBUG_READ`
  - `HBPROBE_REQ_LA_SUBMIT_DEBUG_CLEAR`
- Added `hbprobe_la_submit_debug_info_t`.
- Added an `hb_la_input.c` run mode for post-warmup submit-boundary debug.
- The debug mode uses the same PARLIO RX, BitScrambler, warmup, origin, and
  `s_payload + block_idx * HB_LA_RAW_BLOCK_BYTES` submit boundary calculation as
  the product path.
- Instead of queueing work to the encoder, it records the block index and
  sequence that would have been submitted, stops after the requested number of
  blocks, and lets the host read the original raw bytes from the ring.

Host side:

- Added `code/hbprobe/tools/hb_la_submit_debug.py`.
- It directly uses USB vendor control transfers and local struct definitions.
- It decodes raw 8-byte group-major data naturally and checks `counter16`
  continuity.
- It prints offset scores only to identify byte phase. It does not emit or use a
  corrected stream.

## Verification

Build:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result:

- Build passed.
- Existing `main.c` unused warnings remain.

Flash:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result:

- Flash passed.
- `la-status` returned successfully after re-enumeration.

TX setup:

```text
counter16 1000000 1 1
```

RX debug command, 4096-byte prefixes:

```text
python3 code/hbprobe/tools/hb_la_submit_debug.py \
  --sample-rate-hz 1000000 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --blocks 3 \
  --bytes-per-block 4096 \
  --raw-output artifacts/gate4_mac/submit_debug_counter16_1mhz.raw \
  --json-output artifacts/gate4_mac/submit_debug_counter16_1mhz.json
```

Result:

```text
captured=3/3
origin=1:0
bytes_observed=423353
partial=4025/4032
natural_ok=0
block0 natural_bad=2047/2047 best_offset=7 best_bad=0/2043
block1 natural_bad=2047/2047 best_offset=7 best_bad=0/2043
block2 natural_bad=2047/2047 best_offset=7 best_bad=0/2043
```

RX debug command, full raw blocks:

```text
python3 code/hbprobe/tools/hb_la_submit_debug.py \
  --sample-rate-hz 1000000 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --blocks 3 \
  --bytes-per-block 32256 \
  --raw-output artifacts/gate4_mac/submit_debug_counter16_1mhz_fullblocks.raw \
  --json-output artifacts/gate4_mac/submit_debug_counter16_1mhz_fullblocks.json \
  --allow-natural-mismatch
```

Result:

```text
captured=3/3
origin=1:0
bytes_observed=423353
partial=4025/4032
natural_ok=0
block0 natural_bad=16126/16127 best_offset=7 best_bad=0/16123
block1 natural_bad=16127/16127 best_offset=7 best_bad=0/16123
block2 natural_bad=16127/16127 best_offset=7 best_bad=0/16123
```

## Finding

The product submit-boundary raw blocks are not naturally aligned at offset 0.

For every captured post-warmup submitted block:

- `direct_origin_offset` is still `0`;
- the product code would submit `s_payload + block_idx * 32256`;
- natural offset-0 decode fails;
- offset 7 is naturally continuous across the captured window.

This means the raw block base used by the product submit logic is one byte
earlier than the actual 8-byte BitScrambler group-major boundary:

```text
actual group boundary = submitted raw block base + 7 bytes
```

Equivalently, the previously observed PRLE `rol16(actual, 2)` / one-pair
rotation symptom is explained by a raw byte phase error at the product
post-warmup submit boundary.

No code path has been changed to compensate for that phase.

## Next Step

The debug result proves the failure boundary is at or before the product
post-warmup raw block submit base.

Before changing product behavior, decide which fix direction to test:

1. Change start/delimiter/ring alignment so the real BitScrambler group boundary
   lands at `s_payload + block_idx * HB_LA_RAW_BLOCK_BYTES`.
2. If hardware/driver behavior makes that impossible, explicitly approve a
   submit-base phase adjustment. This would be a data-path policy decision, not
   a hidden host-side compensation.
