# LA PRLE Product Path Decision - 2026-06-17

## Base

- Base commit: `dde58e8 la: harden direct raw gap workflow`
- Scope: report-only decision closeout for Task1.

## Decision

Keep `direct-internal-pair` / 2-channel-pair u64 PRLE as the current HB Probe Node LA product compression path.

The true materialized 16-channel channel-major path remains a reference and future option, not the current hot path.

## Why

Existing benchmark report:

- `report/la_16ch_channel_major_feasibility_retest_20260616.md`

Key numbers for 32KB raw input at 40MHz x 16ch:

| Path | Avg us / 32KB | Max us / 32KB | 40MHz realtime window | Status |
|---|---:|---:|---:|---|
| CPU materialized channel-major + RLE | about 1084 | about 1108 | about 410us | Not feasible |
| Direct per-channel u64 scan from 16x4 layout | about 330 | about 339 | about 410us | Feasible, limited margin |
| 2-channel-pair u64 scan from 16x4 layout | about 205 | about 229 | about 410us | Best current path |

The CPU cost of first materializing true 16ch channel-major dominates. Directly scanning the current 16x4 BitScrambler layout avoids that conversion.

## Current Production Shape

The product PRLE mode is:

```text
la-parlio-rle-psram-bench --mode direct-internal-pair
```

Implementation notes:

- It uses `HBPROBE_LA_PRLE_MODE_DIRECT_INTERNAL_PAIR`.
- Input is the current 16ch/4-sample BitScrambler group layout.
- Each pair byte represents 2 channels x 4 samples.
- RLE unit is u64 over pair-major data, not bit-expanded channel-major data.
- It encodes pairs 0..7 for 16 channels.
- The production encoder uses one `la_prle0` worker pinned to core 0 plus the current encode task handling the other pair range locally. So it is parallel, but not two permanent pair workers.
- PRLE output is written into fixed-size PSRAM blocks with sequence headers for PC-side reordering.

## Existing Validation

Relevant reports:

- `report/la_prle_internal_block_builder_20260616.md`
- `report/la_protocol_batch_stage3_20260617.md`

Known-good points:

- 40MHz x 16ch PRLE direct-internal-pair completed 1MB / 4MB / 8MB raw targets with:
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
  - `direct_overwrite_risk_count=0`
- Protocol batch stage3 used `direct-internal-pair` and exported PRLE captures through the host decoder/converter.
- Latest Task0 5MHz normal streaming regression remained clean:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`

## Tradeoff

The pair-u64 path sacrifices strict per-channel compression independence. Two channels are compressed as one pair stream. This is acceptable for the current product path because:

- It keeps the 40MHz x 16ch encoder within the available CPU window.
- It preserves sample order and is decodable by the PC.
- It is still much more efficient than raw streaming for common protocol waveforms.
- It avoids the CPU-only channel-major materialization cost.

Keep the direct per-channel u64 scanner as a semantic reference and future fallback if a workload needs stronger per-channel separation and has enough timing margin.

## Remaining Follow-up

- Add entropy selection on top of PRLE blocks so high-entropy pair streams can become RAW inside the same PSRAM block format.
- Keep channel-major experiments separate from the product hot path until BitScrambler/DMA/front-end can directly generate a true channel-major layout.
- Use later USB readout tests to compare pair-u64 PRLE versus direct per-channel u64 under actual LA EP pressure.
