# LA Physical Channel Policy And PC-Side Remap

Date: 2026-06-20

## Objective

Clarify and enforce the product boundary:

- Do not modify the P4 PRLE encoder algorithm for arbitrary channel regrouping.
- Do not add a dynamic logical-channel map to PRLE frames.
- Treat BitScrambler lane ordering as a PC/HBView decode/display mapping issue.
- Allow user-facing physical-channel RAW preference only by projecting it to the containing fixed encoder pair.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `docs/hb_probe_node_product_spec.md`
- `docs/hb_la_product_summary_contract.md`

`code/hbprobe/main/hbprobe_la.c` was restored to the latest committed encoder behavior and has no remaining diff.

## Implementation

The host CLI now supports `--raw-channels` as a physical D-channel mask/list, but it does not request firmware channel regrouping.

Projection rule:

```text
physical channel Dn -> fixed PRLE pair floor(n / 2)
```

Example smoke test:

```text
--raw-channels 3,8,12
raw_channel_mask=0x1108
pair_policy=0:mix,1:raw,2:mix,3:mix,4:raw,5:mix,6:raw,7:mix
raw_mask=0x52
```

The CLI no longer sends selector 10..13 for logical pair maps. The PRLE decoder no longer parses a dynamic logical-map frame flag.

## Product Definition Update

The product docs now state:

- HBView/input connector channels are physical D0..D15.
- P4 PRLE encoder pairs are fixed.
- PC/HBView owns fixed BitScrambler lane-to-physical-channel decode/display mapping.
- A physical-channel RAW request applies to the containing fixed pair. If one channel in a pair is RAW-forced, its mate is carried RAW too.
- Protocol decoders must always receive physical D-channel order.

## Verification

Build:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
PASS
```

Flash:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
PASS, app re-enumerated and la-status succeeded
```

Python syntax:

```text
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
PASS
```

Smoke test:

```text
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 10000000 \
  --seconds 0.02 \
  --target-bytes 200000 \
  --payload-bytes 193536 \
  --stream-usb \
  --stream-drain-seconds 0.5 \
  --stream-timeout-ms 50 \
  --raw-channels 3,8,12 \
  --timeout-ms 10000 \
  --quiet
```

Result:

- `raw_mask=0x52`
- `raw_channel_mask=0x1108`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_edata_out_of_range_count=0`
- `usb_stream_submit_count=6`
- `usb_stream_complete_count=6`

## Notes

No HBView source change is needed in this task. The attempted dynamic logical-map decoder change was reverted. HBView should keep using its fixed raw-lane-to-display-channel mapping.

## Next Step

Continue LA product work with the fixed encoder boundary:

1. Keep PRLE product capture on fixed pair RAW/MIX policy.
2. Implement HBView option UI as physical-channel RAW toggles that write pair-granularity policy.
3. Keep all channel display/protocol decode remap in PC/HBView, not in the P4 encoder.
