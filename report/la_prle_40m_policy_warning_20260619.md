# LA PRLE 40 MHz Policy Warning - 2026-06-19

## Goal

Add PC/CLI-side guidance so users do not accidentally treat 40 MSps PRLE MIX as
safe for all 16 channels. This patch does not change firmware, PRLE encoding,
USB streaming, BitScrambler, or capture protocol.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `docs/hb_probe_node_product_spec.md`
- `report/la_prle_40m_policy_warning_20260619.md`

## Implementation

Added host-side policy helpers:

- `prle_pair_policy_mix_pair_count()`
- `prle_pair_policy_40m_tier()`
- `print_prle_pair_policy_guidance()`

40 MSps tiering is based on active MIX pair count:

| Tier | MIX pairs | Product meaning |
| --- | ---: | --- |
| `raw-only` | 0 | All active pairs forced RAW |
| `recommended` | 1..5 | Equivalent to up to 10ch MIX; conservative 40 MSps recommendation |
| `low-margin` | 6 | Equivalent to 12ch MIX; user opt-in/low-margin |
| `risky` | 7..8 | Equivalent to 14/16ch MIX; not default product-safe |

The guidance is printed by:

- `la-product-capture`
- `la-parlio-rle-psram-bench`

The diagnostic benchmark command also prints the resolved pair policy before
starting capture:

```text
prle-pair-policy: active_channels=... pair_policy=... raw_mask=... mix_pairs=...
prle-policy-40m: context=... tier=... active_channels=... active_pairs=...
```

## Validation

Python syntax check:

```bash
python3 -m py_compile \
  code/hbprobe/tools/hbprobe_bulk.py \
  skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py
```

Result: pass.

Host-side policy smoke test:

| Case | Expected | Observed |
| --- | --- | --- |
| 16ch, raw mask `0xff` | `raw-only` | `raw-only` |
| 10ch, all MIX | `recommended` | `recommended` |
| 12ch, all MIX | `low-margin` | `low-margin` |
| 14ch, all MIX | `risky` | `risky` |
| 16ch, raw mask `0xf5` | two MIX pairs, `recommended` | `recommended` |

No firmware rebuild was required.

## Product Impact

The CLI now reflects the latest adversarial 40 MHz MIX calibration:

- 40 MSps 16ch defaults should stay RAW/bounded PSRAM.
- 40 MSps MIX should be guided by MIX pair count, not only active channel count.
- Users can still force pair-level RAW/MIX, but the CLI now labels risky
  combinations and recommends forcing high-activity pairs RAW or reducing sample
  rate.

## Next Work

1. Add the same policy table to HBView UI once the GUI path is connected.
2. Add optional PC-side entropy preview from raw-buffer windows to suggest which
   pairs should be RAW.
3. Add capture failure messages that include the same tier and recommended
   corrective action.
