# LA PRLE MIX Mode Threshold - 2026-06-19

## Goal

Define when the HB Probe Node LA product path may enable PRLE `MIX` mode by
default, based on measured sample-rate x active-channel pressure.

This patch keeps the firmware PRLE architecture unchanged. It changes only the
host-side product governor and product specification:

- no PARLIO mode change
- no BitScrambler change
- no RLE/RAW frame protocol change
- no USB aggregation change
- no direct raw-buffer fallback added to default product flow

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `docs/hb_probe_node_product_spec.md`
- `report/la_prle_mix_mode_threshold_20260619.md`

## Product Policy

The product-visible pair policy remains per 2-channel pair:

- `MIX`: entropy precheck, then pair-u64 RLE for low-entropy data or RAW for
  high-entropy data.
- `RAW`: skip entropy/RLE for that pair and emit RAW.

Default policy now uses this conservative MIX gate:

```text
sample_rate_hz <= 20 MHz
and sample_rate_hz * active_channels <= 240,000,000 channel-samples/s
```

If no user pair policy is supplied and the capture is outside this window, the
host governor forces all active pairs to `RAW`. If the user passes
`--pair-policy` or `--raw-pairs`, the tool respects that explicit policy and
does not override it.

Rationale: short captures can pass while queueing absorbs bursts, but product
default MIX needs average total processing time to stay clearly below the block
interval. The current threshold follows the measured 70% interval-margin line.

## Measured Matrix

Command shape used for the threshold sweep:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --payload-bytes 193536 \
  --sample-rate <rate> \
  --active-channels <channels> \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes 400000 \
  --psram-buffer-bytes 31457280 \
  --fake-usb-stream --stream-ep-count 2 \
  --stream-drain-seconds 1 --timeout-ms 10000 --quiet
```

TX source: ESP32-P4 testbench `counter16` at the same clock rate.

| Sample rate | Active channels | Total avg us | Block interval us | Total/interval | Product default |
| ---: | ---: | ---: | ---: | ---: | --- |
| 10 MHz | 8 | 356 | 1612 | 0.220 | MIX |
| 10 MHz | 10 | 444 | 1612 | 0.275 | MIX |
| 10 MHz | 12 | 510 | 1612 | 0.316 | MIX |
| 10 MHz | 14 | 565 | 1612 | 0.350 | MIX |
| 10 MHz | 16 | 630 | 1612 | 0.390 | MIX |
| 20 MHz | 8 | 407 | 806 | 0.504 | MIX |
| 20 MHz | 10 | 500 | 806 | 0.620 | MIX |
| 20 MHz | 12 | 560 | 806 | 0.694 | MIX |
| 20 MHz | 14 | 620 | 806 | 0.769 | RAW |
| 20 MHz | 16 | 673 | 806 | 0.834 | RAW |
| 30 MHz | 8 | 446 | 537 | 0.830 | RAW |
| 30 MHz | 10 | 545 | 537 | 1.014 | RAW |
| 30 MHz | 12 | 618 | 537 | 1.150 | RAW |
| 30 MHz | 14 | 727 | 537 | 1.353 | RAW |
| 30 MHz | 16 | 768 | 537 | 1.430 | RAW |
| 40 MHz | 8 | 497 | 403 | 1.233 | RAW |
| 40 MHz | 10 | 624 | 403 | 1.548 | RAW |
| 40 MHz | 12 | 750 | 403 | 1.861 | RAW |
| 40 MHz | 14 | 847 | 403 | 2.101 | RAW |
| 40 MHz | 16 | 892 | 403 | 2.213 | RAW |

All rows in this short sweep had `raw_overflow=0`, `encode_overflow=0`, and
`psram_overflow=0`. The default decision is based on realtime margin, not only
on short-run pass/fail.

## Implementation

Added host-side helpers:

- `prle_product_pair_policy_decision()`
- `apply_prle_product_pair_policy()`
- `prle_pair_policy_tokens()`

`la-capture-auto` and `la-product-capture` now use the same product pair policy
for both the entropy probe and the final PRLE capture. This avoids probing with
MIX at 40 MHz x 16ch and then capturing with RAW.

The product summary now includes `product_pair_policy`, including:

- `reason`
- `user_policy`
- `mix_default_allowed`
- `raw_mask`
- `mix_mask`
- `channel_rate`
- safe limits

## Validation

Python syntax:

```text
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
PASS
```

Hardware validation used the current two-board setup:

- TX testbench board on `/dev/cu.usbmodem101`
- HBProbe board on HS USB plus USB Serial/JTAG
- external RX clock: GPIO17 -> GPIO16
- RX edge: negative

### 40 MHz x 16ch Product Default

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate 40000000 --active-channels 16 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes 400000 --psram-buffer-bytes 31457280 \
  --stream-drain-seconds 1 \
  --summary-json capture/prle_mix_threshold_20260619/product_counter16_40m_16ch.json \
  --quiet
```

Result:

| Field | Value |
| --- | ---: |
| policy reason | `default-raw-outside-mix-margin` |
| pair raw mask | `0xff` |
| pair mix mask | `0x00` |
| rle frames | 0 |
| raw frames | 12 |
| raw overflow | 0 |
| encode overflow | 0 |
| psram overflow | 0 |
| total avg/max | 275/774 us |
| block interval | 403 us |
| result | `streaming_live` |

### 20 MHz x 12ch Product Default

Result:

| Field | Value |
| --- | ---: |
| policy reason | `default-mix-with-margin` |
| pair raw mask | `0x00` |
| pair mix mask | `0x3f` |
| rle frames | 12 |
| raw frames | 12 |
| last RLE mask | `0x33` |
| last RAW mask | `0x0c` |
| raw overflow | 0 |
| encode overflow | 0 |
| psram overflow | 0 |
| total avg/max | 562/1042 us |
| block interval | 806 us |
| result | `streaming_live` |

### 20 MHz x 14ch Product Default

Result:

| Field | Value |
| --- | ---: |
| policy reason | `default-raw-outside-mix-margin` |
| pair raw mask | `0x7f` |
| pair mix mask | `0x00` |
| rle frames | 0 |
| raw frames | 12 |
| raw overflow | 0 |
| encode overflow | 0 |
| psram overflow | 0 |
| total avg/max | 244/764 us |
| block interval | 806 us |
| result | `streaming_live` |

## Conclusion

Current product default:

- 40 MHz x 16ch: RAW PRLE, not MIX.
- MIX default is allowed through 20 MHz x 12ch.
- 20 MHz x 14/16ch and all tested 30/40 MHz combinations default to RAW unless
  the user explicitly overrides pair policy.

This keeps the PRLE product path unified while avoiding a default configuration
that consumes more CPU than the block interval.

## Next Work

1. Expose this policy cleanly in the PC/HBView UI: per-pair `RAW`/`MIX`, with a
   warning when user policy is outside the default-safe MIX region.
2. Add longer bounded tests for 20 MHz x 12ch MIX and 40 MHz x 16ch RAW using
   real protocol-like inputs, not only counter16.
3. Add PC-side recommendations when `raw_overflow`/`encode_overflow` occurs:
   reduce sample rate, reduce active channels, or force more pairs to RAW.
