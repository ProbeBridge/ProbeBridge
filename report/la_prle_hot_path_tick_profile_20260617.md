# LA PRLE hot path tick profile, 2026-06-17

## Scope

Base commit: `f9d2c95` plus local PRLE profiling changes.

This task added RAM/cycle-counter timing for the current PRLE product path:

- PARLIO/BitScrambler direct payload completion ISR queue cost.
- Direct payload cache invalidate before encode.
- Dual-core 2-channel-pair u64 PRLE encode:
  - local pair scan
  - worker wait
  - total pair encode
- PRLE frame compact/header assembly.
- frame append into fixed 65024B PSRAM/USB block staging.
- stage acquire/copy/finalize.
- PSRAM writer copy/DMA2D submit.
- USB endpoint submit.

The profiling path stores aggregate counters plus a 16-entry RAM tick ring with absolute CPU ticks for recent encoded blocks. It does not print or allocate in the hot path.

Changed files:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

`hbprobe_la_prle_bench_info_t` was extended with `hot_*` fields. The host prints three new lines:

- `prle-hot`: CPU freq, block interval, ISR queue, cache invalidate, pair encode, local worker work, worker wait.
- `prle-hot-backend`: compact, append, stage acquire/copy/finalize, writer, USB submit.
- `prle-hot-ratio`: total/encode/append cost divided by the realtime block interval.

The RAM tick ring is intentionally only 16 records. A 64-record ring was tested first, but internal RAM is already tight; reducing the ring keeps the diagnostic useful while limiting BSS impact.

## Build And Flash

- Build command: `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
- Result: PASS.
- Final flashed image size: `0x8a300`; app partition free: `0x75d00`.
- Flash command: `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
- Result: PASS.

## PRLE Test Results

Test command pattern:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind density-mixedclk --base-hz <rate>

python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz <rate> \
  --active-channels 16 \
  --target-bytes <target> \
  --psram-buffer-bytes <ring> \
  --payload-bytes 196608 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-chunk-size 65024
```

Raw logs are under `capture/prle_hot_profile_20260617/`.

| Case | interval us | raw overflow | total avg/max us | encode avg/max us | pair avg/max us | compact avg/max us | append avg/max us | msync avg/max us |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10MHz mixed, final ring16 | 1616 | 0 | 1094 / 1885 | 872 / 1162 | 552 / 734 | 189 / 321 | 208 / 998 | 98 / 152 |
| 20MHz mixed, clean pattern start | 808 | 472 | 1393 / 2500 | 1136 / 2345 | 726 / 1826 | 210 / 293 | 242 / 1357 | 147 / 217 |
| 40MHz mixed, clean pattern start | 404 | 522 | 3546 / 6751 | 2703 / 4730 | 1828 / 3097 | 568 / 1183 | 796 / 2465 | 195 / 350 |

Important interpretation:

- 10MHz is clean because total average cost is about 0.68x of the realtime block interval.
- 20MHz is not clean for this mixed waveform because total average cost is about 1.72x of the interval.
- 40MHz is far over budget: total average cost is about 8.78x of the interval.
- USB submit and cache sync are small in this profile. They are not the current bottleneck.
- The main cost is encode plus frame/staging work. At 40MHz, pair encode alone is about 4.5x the realtime interval.

## Cost And Benefit Assessment

1. Highest value: avoid failed RLE scans on high-entropy pair lanes.
   - Benefit: high. Pair encode is 552us at 10MHz mixed and 1828us at 40MHz mixed.
   - Cost: medium. Add a cheap per-pair entropy precheck and emit RAW directly for high-entropy pairs without full RLE scan.
   - Product impact: preserves current mixed RAW/RLE frame format.

2. High value: eliminate `s_prle_frame` compact/memmove path.
   - Benefit: high. Compact + append is about 397us at 10MHz, 452us at 20MHz, and 1364us at 40MHz.
   - Cost: medium/high. Write channel headers and pair payloads directly into the active 65024B block staging layout, or reserve final slots up front.
   - Product impact: frame format can stay unchanged if offsets are planned before write.

3. Medium value: reduce block finalization and stage copy frequency.
   - Benefit: medium. Append max spikes up to 2465us at 40MHz when finalization/split occurs.
   - Cost: low/medium. Tune direct block size and frame/block packing so fewer frames straddle PSRAM blocks.
   - Product impact: affects latency and block geometry, but not protocol if headers remain stable.

4. Medium value: cache invalidate strategy.
   - Benefit: limited but useful. Direct payload M2C cache invalidate is 98-195us average.
   - Cost: medium. Needs careful DMA/cache ownership design; unsafe to remove blindly.
   - Product impact: low if kept inside direct raw/PRLE path.

5. Low value now: USB submit/cache-sync tuning.
   - Benefit: low for current failure. USB submit averages about 57-65us and PSRAM block cache sync is about 9us.
   - Cost: low/medium, but it does not solve 20/40MHz PRLE overflow.

## Regression Notes

PRLE profiling path:

- 10MHz mixed final ring16: PASS, no raw/encode/psram overflow.

Normal `la-capture` path:

- `la-capture --sample-rate 5000000` currently fails at control start with USB pipe error.
- Status after failure reports `last_error=0x101`.
- This occurs even without pattern generation, so it is a normal LA start/resource issue, not a PRLE data overflow.
- This should be handled as a separate internal RAM/PARLIO allocation reliability task before productizing the older normal streaming path.

## Recommendation

Next patch should not spend effort on USB first. The measured priority is:

1. Add per-pair entropy precheck and direct RAW emission for high-entropy pairs.
2. Prototype direct write into PSRAM block staging to remove frame compact/memmove.
3. Re-run the same hot profile at 10/20/40MHz after each change.

