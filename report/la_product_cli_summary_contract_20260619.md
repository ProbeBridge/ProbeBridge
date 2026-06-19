# LA Product CLI Summary Contract - 2026-06-19

## Base

- Base commit: `ecf9e31 la: warn on risky 40mhz mix policies`
- Scope: host-side CLI/product contract only.
- Firmware, PRLE encoder, USB streaming, BitScrambler, and capture protocol were not changed.

## Goal

Make the product-facing LA CLI path easier for HBView to consume:

- `la-product-capture` should automatically allocate product artifact paths.
- Summary JSON should include both requested configuration and observed result.
- 40MS/s PRLE RAW/MIX policy tier should be machine-readable, not only a log line.
- `.sr` generation should continue to auto-convert to `.dsl` through `skill/sr_to_dsview_fast.py`.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `docs/hb_la_product_summary_contract.md`
- `report/la_product_cli_summary_contract_20260619.md`

## Implementation

Added host helpers:

- `la_product_artifact_base()`
- `ensure_la_product_artifacts()`
- `la_capture_config_summary()`

`la-product-capture` now creates default artifact paths unless `--no-product-artifacts` is used:

```text
capture/hb_la_<rate>k_<timestamp>.json
capture/hb_la_<rate>k_<timestamp>.prle
capture/hb_la_<rate>k_<timestamp>.sr
capture/hb_la_<rate>k_<timestamp>.dsl
```

The `.dsl` file is produced indirectly by the existing `write_sigrok_sr()` path, which calls `skill/sr_to_dsview_fast.py`.

The summary JSON now includes:

- `capture_config`: normalized requested configuration.
- `capture_config.pair_policy`: requested per-pair RAW/MIX policy.
- `capture_config.outputs`: requested artifact paths.
- `pair_policy.tier_40m`: machine-readable 40MS/s policy tier.

`la-hbview-capture` now writes `command=la-hbview-capture` into summary JSON instead of the internal `la-capture-auto` implementation name.

## Validation

Python syntax:

```bash
python3 -m py_compile \
  code/hbprobe/tools/hbprobe_bulk.py \
  skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py
```

Result: pass.

Host-side summary smoke test:

- Built a synthetic `la-product-capture` summary.
- Verified schema is `hb_la_product_summary`.
- Verified a 40MS/s 16ch policy with five MIX pairs is classified as `recommended`.
- Verified artifact paths are present in summary.

Result: pass.

Hardware capture was not required for this patch because no firmware or USB data path changed.

## HBView Contract

HBView should use these fields first:

- `result_class`
- `selected_mode`
- `user_message`
- `recommended_action`
- `capture_config`
- `pair_policy.tier_40m`
- `trigger`
- `artifacts.dsl_output`
- `artifacts.sr_output`
- `artifacts.prle_output`

Human-readable CLI logs remain diagnostic only.

## Next Step

Add the HBView/libsigrok side that launches `la-product-capture`, reads the summary JSON, and imports the preferred artifact:

1. trigger-window `.dsl` if present;
2. full `.dsl` if present;
3. `.sr`;
4. `.prle` with a decode/import prompt.
