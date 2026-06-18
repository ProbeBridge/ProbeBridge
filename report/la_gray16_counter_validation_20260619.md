# LA Gray16 Counter Validation - 2026-06-19

## Scope

This task implements the first near-term validation step for the local product
profile: verify that HB LA can capture all 16 channels with a deterministic
Gray-code counter source using direct PSRAM raw-buffer capture.

The hardware loopback used the existing local wiring:

- PARLIO TX data pins to LA0..LA15 according to the product/old local profile
- GPIO17 TX clock output to GPIO16 external LA RX clock input
- Direct PSRAM raw-buffer capture, `indirect_mount=false`
- Raw layout `16x4`, data width 16

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_bottleneck_breakthrough_plan_20260618.md`

## Host Command Added

`hbprobe_bulk.py la-validate-counter`

Default behavior:

- counter source: `gray16`
- pattern TX sample clock: `--sample-rate`
- D0 counter frequency: `sample_rate_hz / 2`
- RX clock: external, GPIO16
- validation edge: `pos`
- raw-buffer readback: first bounded window
- outputs: `.raw`, `.sr`, `.dsl`, and JSON summary under `capture/`

Validation checks:

- direct PSRAM capture completes
- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- bounded readback is safe
- Gray word changes one bit per sample
- Gray-to-binary value increments by 1 modulo 16 bits
- all required channel transition bits are observed

The default initial discard was set to 512 samples. A 2MS/s run with only 16
discarded samples showed one startup transient; 512 samples removed this
startup-only artifact.

## Test Results

| Sample Rate | D0 Frequency | Edge | Result | Bad | Duplicate | Jump | Gray Hamming Bad | Transition Mask | RX Overflow |
|---:|---:|---|---|---:|---:|---:|---:|---|---:|
| 2 MHz | 1 MHz | neg, discard 512 | pass | 0 | 0 | 0 | 0 | `0xffff` | 0 |
| 10 MHz | 5 MHz | pos | pass | 0 | 0 | 0 | 0 | `0xffff` | 0 |
| 20 MHz | 10 MHz | pos | pass | 0 | 0 | 0 | 0 | `0xffff` | 0 |
| 40 MHz | 20 MHz | pos | pass | 0 | 0 | 0 | 0 | `0xffff` | 0 |

Counterexample:

- 10 MHz with `neg` edge failed deterministically.
- Adjacent raw Gray words often changed one bit, but decoded binary values
  jumped by large non-1 steps.
- Therefore the current GPIO17->GPIO16 TX/RX clock loopback validation should
  use `pos` sampling edge.

## Generated Captures

Representative output files:

- `capture/hb_gray16_sample_2000k_20260619_014619.dsl`
- `capture/hb_gray16_sample_10000k_20260619_014648.dsl`
- `capture/hb_gray16_sample_20000k_20260619_014657.dsl`
- `capture/hb_gray16_sample_40000k_20260619_014723.dsl`

Each run also generated matching `.raw`, `.sr`, and `.json` files.

## Conclusion

The direct PSRAM raw-buffer path can capture a deterministic 16-channel Gray
counter up to 40MS/s sample clock, corresponding to a 20MHz D0 counter signal,
with no overflow and correct sample sequence after startup discard.

This validates the local 16-channel data wiring, BitScrambler 16x4 raw layout,
direct PSRAM capture path, and host-side raw decode order for the current
product/old local pin profile.

## Next Step

Proceed to D15/LA15 coarse trigger validation using the same Gray/counter source
and direct raw-buffer capture path.
