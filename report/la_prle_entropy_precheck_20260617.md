# LA PRLE entropy precheck, 2026-06-17

## Scope

Base commit: `f9a5493 la: profile prle hot path timing`.

This patch adds a conservative per-pair entropy precheck to the direct-internal-pair PRLE path. It does not change the PARLIO/BitScrambler receive mode, PSRAM block format, USB endpoint policy, or host frame protocol.

Changed files:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

The precheck samples only the first 64 u64 words of each 2-channel pair lane:

- It uses the same 16ch/4s strided gather as the current pair RLE path.
- It only counts adjacent u64 transitions.
- It does not write RLE output, allocate, log, or touch USB.
- If transition ratio is at least 3/4, the pair is emitted as RAW immediately.
- Otherwise the existing pair u64 RLE encoder runs unchanged.

New status fields:

- `entropy_precheck_sample_words`
- `entropy_precheck_ratio_num`
- `entropy_precheck_ratio_den`
- `entropy_precheck_count`
- `entropy_precheck_raw_forced_count`
- `entropy_precheck_rle_allowed_count`
- `entropy_precheck_avg_us`
- `entropy_precheck_max_us`

The host prints these in a new `prle-entropy` line.

## Build And Flash

- Build command: `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
- Result: PASS.
- Final image size: `0x8a4b0`; app partition free: `0x75b50`.
- Flash command: `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
- Result: PASS.

## Test Results

Test command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind density-mixedclk --base-hz <rate>

python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz <rate> \
  --active-channels 16 \
  --target-bytes 1048576 \
  --psram-buffer-bytes 4194304 \
  --payload-bytes 196608 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-chunk-size 65024
```

Raw logs are under `capture/prle_entropy_precheck_20260617/`.

| Case | raw overflow before | raw overflow after | pair avg before | pair avg after | total avg before | total avg after | precheck avg/max | raw forced / checks |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10MHz mixed | 0 | 0 | 552us | 481us | 1094us | 1014us | 6 / 47us | 96 / 255 |
| 20MHz mixed | 472 | 170 | 726us | 607us | 1393us | 1267us | 8 / 123us | 75 / 200 |
| 40MHz mixed | 522 | 229 | 1828us | 1064us | 3546us | 2413us | 10 / 47us | 64 / 64 |

The precheck improved all tested mixed-density cases. It is especially useful when a pair lane is high-entropy enough that the old RLE path would spend time producing run records and then fall back to RAW.

## Interpretation

The precheck cost is small in the tested path:

- 10MHz: 6us average
- 20MHz: 8us average
- 40MHz: 10us average

This is much lower than the full failed-RLE path because it only samples a short window and never writes RLE records. A full-block entropy pass would not have this property and would be close to a second RLE scan.

The 40MHz case still does not meet realtime. After precheck, all pairs are forced RAW, but the `pair encode` stage still averages 1064us while the realtime block interval is 404us. That remaining cost is mostly RAW pair lane extraction from the 16ch/4s group-major layout plus frame assembly/staging. So precheck is useful but not sufficient.

## Regression Notes

PRLE direct-internal-pair:

- 10MHz mixed external clock: PASS, no raw/encode/psram overflow.
- 20MHz and 40MHz still overflow, but less than the previous profile.

Normal `la-capture`:

- `la-capture --sample-rate 5000000 --seconds 0.2` still fails at control start.
- Status after failure reports `last_error=0x101`.
- This was already tracked as `Normal LA start 0x101 reliability` in `report/todo.md`.

## Recommendation

Keep the precheck. It gives measurable benefit at low implementation cost and does not alter the external frame protocol.

Next optimization should not tune the precheck threshold first. The measured next targets are:

1. Remove or reduce RAW pair lane extraction cost when precheck forces RAW for many pairs.
2. Write pair payloads directly into the 65024B PSRAM/USB block staging layout to remove frame compact and append copies.
3. Consider a dedicated all-RAW direct block mode for fully high-entropy captures, because 40MHz mixed now degenerates to RAW for all pairs.
