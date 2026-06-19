# LA 40 MHz MIX Active Channel Limit - 2026-06-19

## Goal

Measure how many active channels can use PRLE `MIX` mode at 40 MHz on the
current P4-only LA product path.

This test answers a narrower question than the general product default policy:

- waveform: `counter16` from the second ESP32-P4 PARLIO TX board
- capture clock: external, GPIO17 -> GPIO16, negative edge
- path: PARLIO RX -> BitScrambler -> direct internal PRLE block -> PSRAM block ring
- mode: explicit `MIX`, not product default RAW governor

The test does not prove worst-case arbitrary input. It is a high-activity mixed
counter pattern that exercises both RLE and RAW pairs.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_40mhz_mix_active_channel_limit_20260619.md`

## Code Change

The PRLE benchmark/product active channel lower bound was relaxed:

```text
HBPROBE_LA_PRLE_BENCH_MIN_ACTIVE_CHANNELS: 8 -> 2
hbprobe_bulk.py la-parlio-rle-psram-bench: --active-channels 2..16
product pair policy clamp: 2..16
```

No PRLE frame format, BitScrambler program, USB aggregation, RLE algorithm, or
PARLIO receive mode was changed.

## Test Setup

TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000
```

Representative capture command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --payload-bytes 193536 \
  --sample-rate 40000000 \
  --active-channels <N> \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes 24000000 \
  --psram-buffer-bytes 31457280 \
  --fake-usb-stream --stream-ep-count 2 \
  --summary-json capture/prle_40m_mix_lowch_20260619/...json \
  --stream-drain-seconds 1 --timeout-ms 10000 --quiet
```

For 2/4/6/8ch, an 8 MB target was also enough to establish the trend. For
10/12/14/16ch, 24 MB target was used.

## Timing Interpretation

Direct-block PRLE uses two block workers. A raw block arrives about every
`403 us` at 40 MHz, but each worker receives alternating blocks. Therefore the
rough per-worker budget is:

```text
worker_budget_us ~= 2 * 403 us = 806 us
```

`total_avg_us / 806 us` is the useful margin estimate. Queue high watermark and
overflow counters remain the final pass/fail indicators.

## 40 MHz Counter16 MIX Matrix

All rows below used explicit `MIX` for all active pairs.

| Active channels | raw ovf | encode ovf | psram ovf | raw q high | Frames | RLE frames | RAW frames | total avg us | Worker budget use | Last RLE mask | Last RAW mask | Ratio x1000 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- | ---: |
| 2 | 0 | 0 | 0 | 2/5 | 248 | 248 | 0 | 120 | 0.15 | `0x01` | `0x00` | 460800 |
| 4 | 0 | 0 | 0 | 2/5 | 248 | 248 | 0 | 172 | 0.21 | `0x03` | `0x00` | 350608 |
| 6 | 0 | 0 | 0 | 3/5 | 248 | 248 | 248 | 239 | 0.30 | `0x03` | `0x04` | 7798 |
| 8 | 0 | 0 | 0 | 3/5 | 248 | 248 | 248 | 308 | 0.38 | `0x03` | `0x0c` | 3943 |
| 10 | 0 | 0 | 0 | 4/5 | 744 | 744 | 744 | 385 | 0.48 | `0x13` | `0x0c` | 3455 |
| 12 | 0 | 0 | 0 | 4/5 | 744 | 744 | 744 | 466 | 0.58 | `0x33` | `0x0c` | 3346 |
| 14 | 0 | 0 | 0 | 4/5 | 744 | 744 | 744 | 573 | 0.71 | `0x73` | `0x0c` | 3314 |
| 16 | 0 | 0 | 0 | 4/5 | 744 | 744 | 744 | 653 | 0.81 | `0xf3` | `0x0c` | 3297 |

## Real USB Stream Spot Check

One 16ch test used real two-EP LA USB streaming instead of fake completion:

| Field | Value |
| --- | ---: |
| active channels | 16 |
| target bytes | 24,000,000 |
| raw/encode/psram overflow | 0 / 0 / 0 |
| frame count | 467 |
| total avg/max | 588 / 1543 us |
| worker0 avg/max | 606 / 1134 us |
| worker1 avg/max | 734 / 1543 us |
| result class | `bounded_full` |
| psram full stop | 1 |

Interpretation: capture itself remained valid, but live USB drain did not keep
up during this short run, so the PSRAM bounded capture policy stopped cleanly.
This is not a capture overflow. The product must continue draining saved data
after stop.

## Answer: 40 MHz MIX Max Channels

For this `counter16` mixed-entropy input:

- 16ch explicit MIX can complete bounded capture without raw/encode/psram
  overflow in the tested 24 MB window.
- 16ch has little margin and should be treated as experimental, not a robust
  default claim.
- 14ch has about 29% worker-budget headroom in this test.
- 12ch has about 42% worker-budget headroom and is the safer product-quality
  MIX point for 40 MHz on the current software path.

Recommended product tiers:

| 40 MHz MIX tier | Max active channels | Meaning |
| --- | ---: | --- |
| Conservative default | 12ch | Enough margin for product UI default on similar mixed inputs |
| Relaxed / user opt-in | 14ch | Works here, but margin is thinner |
| Experimental bounded | 16ch | Works for `counter16`, but no robust worst-case margin |

The default host governor should remain conservative until an adversarial MIX
pattern test is added. A user override can expose 14/16ch MIX with warnings and
fallback guidance.

## Remaining Risks

- `counter16` is not worst-case RLE CPU input. The worst case is a near-threshold
  pattern that passes entropy precheck but produces many short RLE runs.
- Long repeated PRLE benchmark runs still reveal resource-lifecycle sensitivity:
  after a large run, internal free memory can remain low until reset/app restart.
  This did not affect single-run product capture, but it should be fixed before
  release.
- Live USB drain for many small compressed blocks needs better post-stop drain
  handling. Bounded capture remains valid, but host UX should keep reading saved
  blocks after `bounded_full`.

## Next Work

1. Add an adversarial mixed pattern generator and repeat the 40 MHz channel
   sweep.
2. Update HBView/CLI policy:
   - default 40 MHz MIX up to 12ch for similar mixed inputs,
   - warn for 14ch,
   - mark 16ch MIX experimental/user override.
3. Fix PRLE benchmark resource release so repeated large captures do not require
   app reset to restore internal free memory.
