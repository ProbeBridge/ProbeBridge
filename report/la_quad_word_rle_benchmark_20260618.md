# LA 4-Channel u64 RLE Benchmark - 2026-06-18

## Scope

This test adds benchmark-only 4-channel/u64 RLE paths for the ESP32-P4 HBProbe LA encoder.
The normal LA PRLE streaming frame format is not changed.

The goal is to evaluate whether treating 4 logic channels as the RLE minimum unit can reduce
CPU load enough to justify the compression tradeoff.

## Code Changes

- `code/hbprobe/main/hbprobe_la.c`
  - Added `quad-word-direct` and `quad-word-direct-dual-entropy` benchmark paths.
  - Added a 16x4 BitScrambler quad/u64 scanner.
  - Added quad-lane entropy selection so high-entropy quad lanes can fall back to raw.
  - Reused the existing dual-worker benchmark harness.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added CLI path names for the new quad benchmark paths.
  - Updated benchmark output labels so pair paths print `pairs`, quad paths print `quads`.

Note: in the raw firmware result fields, `rle_channel_count`, `raw_channel_count`, and masks mean
logical lanes for the selected path. For the quad path they are quad lanes, not individual channels.

## Verification

Build:

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\hbprobe
$env:TEMP='G:\tmp'
$env:TMP='G:\tmp'
. G:\esp32-s3\esp-idf\export.ps1
idf.py build
```

Result: build passed.

Host script syntax:

```powershell
python -m py_compile code\hbprobe\tools\hbprobe_bulk.py
```

Result: passed.

Benchmark logs were written under:

```text
capture/la_quad_word_rle_20260618/
```

## Dense SPI Synthetic Results

Common settings:

- `--word-bits 64`
- `--word-buffer-bytes 32320`
- `--word-iterations 20`
- `--sample-rate-hz 40000000`
- `--active-channels 16`
- default synthetic SPI: 10 MHz, 64-byte bursts, 8-bit gaps
- scanned bytes: 32256
- block interval at 40 MHz x 16ch: 404 us

| Path | Lanes | RLE lanes | Raw lanes | Ratio | Avg scan | Max scan | Margin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `pair-word-direct` | 8 pairs | 4 | 4 | 1.929x | 320 us | 353 us | 1.262x |
| `pair-word-direct-dual-entropy` | 8 pairs | 4 | 4 | 1.929x | 201 us | 218 us | 2.009x |
| `quad-word-direct` | 4 quads | 0 | 4 | 1.000x | 112 us | 155 us | 3.607x |
| `quad-word-direct-dual-entropy` | 4 quads | 0 | 4 | 1.000x | 92 us | 107 us | 4.391x |

The quad path is much cheaper in CPU time on this dense pattern, but all four quad lanes are
classified as raw. It therefore loses the compression benefit that the pair path still gets from
separating lower-entropy adjacent pairs.

## Sparse Variant Results

Settings changed from the dense run:

- `--spi-clock-hz 1000000`
- `--spi-burst-bytes 16`
- `--spi-gap-bits 128`

| Path | Lanes | RLE lanes | Raw lanes | Ratio | Avg scan | Max scan | Margin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `pair-word-direct-dual-entropy` | 8 pairs | 1 | 7 | 1.050x | 160 us | 182 us | 2.525x |
| `quad-word-direct-dual-entropy` | 4 quads | 0 | 4 | 1.000x | 92 us | 98 us | 4.391x |

Even when the SPI stream is made less dense, the current synthetic scenario still causes each
4-channel quad lane to be classified as raw. This confirms the expected tradeoff: the 4-channel
unit reduces iteration count and CPU time, but it is more sensitive to mixing high-entropy and
low-entropy channels in the same lane.

## Conclusion

The benchmark-only 4ch/u64 path is valid and fast:

- dense default: `quad-word-direct-dual-entropy` is about 2.18x faster than
  `pair-word-direct-dual-entropy` by scan time, 92 us vs 201 us.
- it gives 4.391x real-time margin for a 40 MHz x 16ch 32 KB block in the current benchmark.
- it does not preserve compression ratio on the existing `spi-dense` synthetic workload.

This path should not replace pair-lane PRLE globally yet. It is a good candidate for a selectable
per-channel grouping mode, where high-entropy channels are deliberately grouped together and
low-entropy channels are kept in pair or single-channel RLE lanes.

## Next Steps

1. Add a synthetic or replay benchmark that can model independent channel entropy instead of only
   `spi-dense`.
2. Add a channel grouping policy prototype:
   - `phy_ch -> logic_ch` table remains user-visible.
   - encoder grouping table packs known high-entropy channels into the same quad lane.
   - low-entropy channels stay in pair lanes or single lanes.
3. Benchmark mixed pair/quad frame planning before changing the normal PRLE stream format.
4. Only integrate the quad path into live LA after the grouping policy shows a net benefit on
   representative captures.
