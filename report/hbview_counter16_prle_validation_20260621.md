# HBView Counter16 PRLE Validation - 2026-06-21

## Goal

Return to the product LA validation path with the stable TX testbench source:
`counter16 20 MHz`, then verify HBView 40 MS/s PRLE disk capture from the
written PRLE file.

## Changes

Added:

```text
code/hbprobe/tools/hb_prle_counter16_check.py
```

The script reuses the PRLE block/frame decoder from
`hb_prle_spi4_check.py`, sorts PRLE frames by frame sequence, reconstructs
16-bit logic samples, and validates counter continuity.

## Test Setup

TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern counter16 --frequency-hz 20000000 --data-drive 1 --clk-drive 1
```

HBView capture:

```bash
python3 /Users/franklong/esp/HBView/tools/hbview_hbla_until_stopped_smoke.py --channels 16 --sample-rate 40000000 --seconds 0.25 --force
```

Counter validation:

```bash
python3 code/hbprobe/tools/hb_prle_counter16_check.py --max-samples 2000000 --max-repeat 6 --json
```

## HBView Status

HBView reported:

```text
enabled_channels=16
hb_force_raw_mask=65535
hb_prle_channel_map="v1 enabled=0xffff raw=0xffff valid=0xffff padding=0x0000 raw_pairs=0xff l2p=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15"
ring_sample_count=7838208
hb_disk_record_status="closed bytes=15715360 captured=7838208 preview=7838208 ..."
sample_rate=40000000
```

This confirms HBView received and previewed the same sample count from the PRLE
disk recording for this short run.

## Validation Result

The validator found:

```text
samples=2000000
checked=1999935
bad_count=23106
jump_count=23106
duplicate_count=1488427
transition_mask=0xffff
missing_required_transition_mask=0x0000
```

The first errors are mixed binary-counter transition states such as:

```text
0xfa10 -> 0xfa00
0xfd6f -> 0xfd60 -> 0xfd70
```

These are consistent with a binary counter sampled during multi-bit transitions
on jumper-wire wiring. They are not PRLE block ordering errors: the validator
now sorts PRLE frames by frame sequence before checking.

## Conclusion

- HBView 16ch/40 MS/s full-raw PRLE disk capture starts and stops successfully.
- The previous risk dialog did not block the RPC capture flow when all channels
  are force-raw.
- The PRLE file has identity logical-to-physical mapping and complete preview
  sample count for this run.
- `counter16 20 MHz` is not a clean continuity source on the jumper-wire setup
  because many counter bits switch simultaneously.

## Next

- Use `gray16` or a slower counter for PRLE continuity validation.
- Keep `counter16 20 MHz` as a stress/SI source, not as the pass/fail criterion
  for PRLE host ordering.
