# LA PRLE Pair Policy Product Path

Date: 2026-06-19

Base commit: `b8fd8ba la: add pc prle entropy diagnostics`

## Scope

This change records the LA product direction and adds the first product-facing
PRLE pair policy control:

- Default capture model is bounded PSRAM capture, not infinite streaming.
- PSRAM-full is a normal bounded capture completion condition.
- User-tunable pair policy is `MIX` or `RAW` per 2-channel pair.
- There is no product-facing `RLE only` policy. The existing force-RLE switch
  remains benchmark-only.

## Files Changed

- `docs/hb_probe_node_product_spec.md`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware Changes

Added PRLE selector `9`:

```text
selector 9: requested_pair_raw_mask
```

The mask is clipped to active pairs and ORed after the entropy precheck:

```text
effective_raw_mask = entropy_raw_mask | user_raw_mask
```

Therefore:

- `MIX` pairs still use entropy-guided RAW/RLE selection.
- `RAW` pairs skip RLE and emit RAW.
- forced group-raw diagnostics still force all active pairs RAW.

The PRLE benchmark active-channel lower bound is changed from 9 to 8 so the
8/10/12/14/16 channel product matrix can be tested.

## Status Fields

`hbprobe_la_prle_bench_info_t` now reports:

- `pair_policy_raw_mask`
- `pair_policy_mix_mask`
- `last_entropy_raw_mask`
- `last_user_raw_mask`

Host protocol size changed from:

```text
<IHH + 236 * I + 12 * Q
```

to:

```text
<IHH + 240 * I + 12 * Q
```

Do not mix this host tool with older firmware for PRLE status reads.

## Host Tool Changes

Added arguments:

```text
--raw-pairs 2,3
--pair-policy mix,mix,raw,mix,...
```

`--raw-pairs` ORs additional RAW pairs into the policy. Pair indexes are logical
2-channel PRLE pairs, pair 0 first.

The host now prints policy and last encoder masks in `prle-entropy` and
`entropy-probe` output.

## Result Classification

PRLE product result classification now separates:

- realtime processing exceeded: `raw_overflow`, `encode_overflow`,
  `direct_overwrite_risk_count`
- bounded completion: `psram_full_stop_requested`, `psram_overflow`,
  `psram_block_overflow_count`
- internal/readback errors: `psram_block_header_error_count`,
  `usb_stream_xfer_fail_count`

This matches the product rule: bounded PSRAM full stops capture and uploads
remaining captured data; it is not the same as encode overflow.

## Validation

Build:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: PASS.

Host checks:

```text
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: PASS.

Protocol/key check:

```text
fmt_size=1064
keys=255
expected_values=255
```

Pair policy parser smoke:

```text
16ch --raw-pairs 2,3 -> mask 0x0c
10ch --pair-policy mix,raw,mix,raw,mix -> mask 0x0a
8ch --raw-pairs 7 -> rejected, active pair range 0..3
```

Firmware flash:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Flash write/verify: PASS.

Startup log through USB Serial/JTAG showed the new app booted and installed
TinyUSB:

```text
App version: b8fd8ba-dirty
TinyUSB Driver installed on port 1
HBProbe ESP32-P4 USB HS vendor bulk ready
```

Hardware PRLE smoke was not completed because macOS did not enumerate the
`0d28:0205` HBProbe HS device after startup, even though the firmware boot log
reached TinyUSB initialization. Current visible USB devices were only the two
ESP32-P4 USB Serial/JTAG devices.

## Remaining Issue

Resolve why the HS device does not enumerate after this flash on the local
setup. The firmware reaches `TinyUSB Driver installed on port 1`, so the next
debug step is USB DWC/TinyUSB enumeration state rather than PRLE policy logic.

## Next Step

After HS enumeration is restored, run:

```text
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate-hz 40000000 \
  --active-channels 12 \
  --target-bytes 1048576 \
  --raw-pairs 2 \
  --no-active-status-poll \
  --quiet
```

Verify:

- `pair_policy_raw_mask` reports the requested mask.
- `last_user_raw_mask` matches the policy.
- `last_entropy_raw_mask` remains entropy-only.
- `last_raw_mask` equals entropy RAW OR user RAW.
- bounded-full is reported separately from encode/raw overflow.
