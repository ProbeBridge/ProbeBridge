# LA PRLE direct warmup gap fix - 2026-06-17

## Background

The user reported that `hbprobe_prle_40m_pwm_gapfix.dsl` still had one
visible gap of about 32 us.

The affected file was:

- `capture/la_prle_gapfix_20260616/hbprobe_prle_40m_pwm_gapfix.sr`
- `capture/la_prle_gapfix_20260616/hbprobe_prle_40m_pwm_gapfix.dsl`

Analysis of that capture showed:

- Sample rate: 40 MHz
- Affected channel: D1
- Gap: sample 8800..10082
- Length: 1282 samples, about 32.05 us
- D2/D3 had no matching long run

Direct raw-buffer PWM captures did not show the D1 gap, so the source GPIO
pattern and basic PARLIO/BitScrambler raw path were not the cause.

## Root Cause

The PRLE direct-internal-pair path uses `indirect_mount=false` and a circular
app-owned internal DMA payload. The ISR originally waited for one full payload
ring before queueing the first 32 KiB block to the encoder:

```c
s_prle_direct_warmup_bytes = s_prle_direct_payload_bytes;
```

However, the first `on_partial_receive` callback can start at an arbitrary
descriptor/payload offset. With only one warmup ring, the logical
`bytes_observed` threshold can mark a physical 32 KiB block as ready before
every byte in that block has been refreshed after the initial zeroed payload.

The PRLE frame confirmed this: frame 0 pair0 contained a zero RLE run of
40 u64 units. Each u64 covers 32 samples for the 2-channel pair, so:

- 40 u64 * 32 samples = 1280 samples
- 1280 / 40 MHz = 32 us

This matched the visible D1 gap.

## Fix

Changed the direct PRLE warmup from one circular payload ring to two rings:

```c
#define HBPROBE_LA_PRLE_DIRECT_WARMUP_RINGS 2ULL

s_prle_direct_warmup_bytes =
    (uint64_t)s_prle_direct_payload_bytes *
    HBPROBE_LA_PRLE_DIRECT_WARMUP_RINGS;
```

This keeps the direct payload, PRLE frame format, RLE algorithm, USB stream,
BitScrambler program, and normal LA streaming path unchanged.

The cost is only startup latency. With the current 192 KiB direct payload at
40 MHz x 16ch, the extra warmup is about 2.46 ms.

## Test Result

New test output:

- PRLE: `capture/la_prle_gapcheck_20260617_warmup2/hbprobe_prle_40m_pwm_warmup2.prle.bin`
- SR: `capture/la_prle_gapcheck_20260617_warmup2/hbprobe_prle_40m_pwm_warmup2.sr`
- DSL: `capture/la_prle_gapcheck_20260617_warmup2/hbprobe_prle_40m_pwm_warmup2.dsl`
- Gap analysis: `capture/la_prle_gapcheck_20260617_warmup2/hbprobe_prle_40m_pwm_warmup2.gap_analysis.json`

40 MHz PRLE direct-internal-pair PWM result:

| Field | Result |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_edata_out_of_range_count | 0 |
| direct_overwrite_risk_count | 0 |
| direct_completed_blocks / encoded | 128 / 128 |
| raw_bytes_encoded | 4,194,304 |
| PRLE frames | 128 |
| D0 long runs | 0 |
| D1 long runs | 0 |
| D2 long runs | 0 |
| D3 long runs | 0 |

Normal 5 MHz streaming regression:

| Field | Result |
|---|---:|
| rx_overflow | 0 |
| comp_overflow | 0 |
| usb_overflow | 0 |
| raw_ring_high_watermark | 3 / 8 |
| comp_ring_high_watermark | 28 / 32 |
| P4 -> PC throughput | about 11.28 MB/s |

## Notes

- The user's reported loose `GPIO30 -> GPIO43` wiring corresponds to D4/LA4.
  This gap was on D1 and reproduced before/after the wiring note, so it was a
  separate firmware-side PRLE warmup issue.
- Current direct-internal-pair PRLE uses the pair-u64 codec, but the active
  worker creation path still only keeps one pair worker task. That is a
  separate throughput optimization item, not part of this gap fix.

## Recommendation

Keep the two-ring warmup for direct PRLE until the block ownership logic is
rewritten to derive stable block completion from physical descriptor offsets.
The warmup fix is simple and product-safe for bounded PRLE capture because it
does not alter the capture format or normal streaming behavior.
