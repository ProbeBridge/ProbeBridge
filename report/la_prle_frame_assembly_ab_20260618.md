# LA PRLE Frame Assembly A/B Benchmark - 2026-06-18

## Context

Base commit: `c96729a docs: profile prle real waveform bottlenecks`

Goal: compare the current PRLE pair frame assembly path against a two-pass exact-layout encoder, without changing the production capture path.

The specific question was whether writing the mixed RAW/RLE pair frame as exact continuous layout can beat the current fixed-slot payload plus compact `memmove` approach. The concern was valid because a small-fragment append path had previously looked worse, and it can also reduce the benefit of large contiguous DMA/PSRAM staging.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
  - Added benchmark-only word-RLE path `prle-pair-frame-ab`.
  - Added a measurement pass for 16ch/4s pair-u64 RLE length.
  - Added a two-pass exact PRLE pair frame encoder for A/B comparison.
  - Added firmware-local A/B benchmark that compares current output and exact-layout output byte-for-byte.
- `code/hbprobe/main/hbprobe_usb.h`
  - Extended `hbprobe_la_word_rle_bench_info_t` with PRLE frame A/B timing and size fields.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added host support for `--word-path prle-pair-frame-ab`.
  - Added compact output for current compact path vs exact two-pass path.

No production LA streaming path, PRLE capture mode, RLE policy, BitScrambler program, USB aggregation, or host LA frame protocol was changed.

## Benchmark Design

The benchmark generates synthetic 16ch/4s SPI-like data in internal RAM, then runs:

1. Current production-like PRLE pair frame encoder:
   - fixed per-pair slot layout
   - final compacting `memmove` when mixed RAW/RLE payloads leave holes

2. New exact two-pass encoder:
   - pass 1 measures each pair's encoded size and decides RAW/RLE
   - pass 2 writes the exact continuous PRLE pair frame into scratch memory

Both encoders write the same existing PRLE pair frame protocol. The benchmark compares the two outputs byte-for-byte and reports `transform_match`.

The exact encoder is benchmark-only. It is not selected for production.

## Build And Flash

Build command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: passed.

Flash command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: firmware flashed successfully. The helper's final ROM `read-mem` reconnect check can fail after clearing force-download because the target leaves ROM mode; subsequent USB LA status worked.

## A/B Results

All tests used:

- 16 channels
- 40 MHz sample rate
- 16ch/4s BitScrambler layout
- 32,320 byte raw block
- 20 benchmark iterations

| Waveform | RLE pairs | RAW pairs | Frame size | Current avg/max | Exact avg/max | Exact plan | Exact emit | Speedup | Realtime margin |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SPI 1 MHz, 64B burst, 8-bit gap | 0 | 8 | 32,368 B | 115 / 126 us | 115 / 120 us | 112 / 117 us | 0 / 0 us | 1.000x | 3.513x |
| SPI 10 MHz, 64B burst, 8-bit gap | 4 | 4 | 16,844 B | 512 / 629 us | 626 / 718 us | 211 / 253 us | 410 / 437 us | 0.817x | 0.645x |
| SPI 20 MHz, 64B burst, 8-bit gap | 4 | 4 | 17,420 B | 515 / 519 us | 631 / 634 us | 212 / 216 us | 415 / 419 us | 0.816x | 0.640x |

Byte-for-byte validation:

- SPI 1 MHz: `transform_match=1`
- SPI 10 MHz: `transform_match=1`
- SPI 20 MHz: `transform_match=1`

## Regression Smoke

Existing pair direct dual-entropy benchmark:

- Command path: `pair-word-direct-dual-entropy`
- Result: `last_error=0`, `transform_match=1`
- Timing: 208 / 259 us per 32,320 B block
- Realtime margin at 40 MHz: 1.942x

Existing PRLE direct-internal-pair smoke at 10 MHz:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_overwrite_risk_count=0`
- `profile_compact_memmove_count=64`
- `profile_compact_memmove_bytes=832`
- total avg/max: 1126 / 1993 us
- block interval: 1616 us

## Conclusion

Two-pass exact frame assembly is correct but not a useful production replacement now.

For mixed RAW/RLE pair payloads, it is slower because the first pass duplicates the RLE scan before the second pass emits the payload. The small compact `memmove` in the current path is cheaper than rescanning the block:

- 10 MHz SPI: current 512 us, exact 626 us
- 20 MHz SPI: current 515 us, exact 631 us

For all-RAW/group-raw cases, exact and current are equivalent, but that case already bypasses the mixed compact cost.

Recommendation: keep the current fixed-slot plus compact path for now. Do not switch production PRLE to the two-pass exact encoder.

## Next Optimization Direction

The next useful work should avoid duplicate scans:

1. Keep fixed-slot plus compact and reduce compact cost only when compact bytes are large.
2. Consider a protocol/parser extension with a header table plus payload region so pair payload holes do not need compaction. This would require host parser changes.
3. Reduce pair-worker scheduling/wait overhead in the dual-core encoder.
4. Merge entropy precheck and RLE emit state where possible, but avoid a full second scan.
5. Treat high-entropy/all-RAW captures as bounded raw-buffer mode rather than trying to force PRLE streaming.

