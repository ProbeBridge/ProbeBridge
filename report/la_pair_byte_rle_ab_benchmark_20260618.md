# LA Pair Byte RLE A/B Benchmark - 2026-06-18

## Base

- Base commit: `f436811 la: add block-level prle benchmark mode`
- Goal: test whether direct pair-byte RLE can beat the current pair-u64 RLE by removing the `shift/or` gather used to form each `u64`.
- Firmware change: none. Existing `la-word-rle-bench` already supports the needed paths:
  - pair-u64: `--word-path pair-word-direct --word-bits 64`
  - pair-byte: `--word-path pair-word-direct --word-bits 8`
  - pair-u64 dual/entropy: `--word-path pair-word-direct-dual-entropy --word-bits 64`

## What Was Tested

The benchmark used synthetic SPI-like 16ch/4s group-major data in internal RAM. No PARLIO, PSRAM, USB streaming, or production encoder path was changed.

Each pair is one byte per 4-sample group. The current pair-u64 path compares one gathered `u64` per 8 groups:

```text
u64 = raw[pair + 0*8] | raw[pair + 1*8] << 8 | ... | raw[pair + 7*8] << 56
```

The pair-byte test compares each `raw[pair + group*8]` byte directly, so it removes gather shifts but performs 8x more compare/feed iterations.

## Test Commands

```bash
code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --word-path pair-word-direct --word-bits 64 \
  --word-buffer-bytes 32320 --word-iterations 30 \
  --sample-rate-hz 40000000 --active-channels 16 \
  --spi-clock-hz 10000000 --spi-burst-bytes 64 --spi-gap-bits 8

code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --word-path pair-word-direct --word-bits 8 \
  --word-buffer-bytes 32320 --word-iterations 30 \
  --sample-rate-hz 40000000 --active-channels 16 \
  --spi-clock-hz 10000000 --spi-burst-bytes 64 --spi-gap-bits 8
```

Sparse SPI tests used `--spi-clock-hz 1000000 --spi-burst-bytes 16 --spi-gap-bits 128`.

Raw logs:

- `capture/pair_byte_rle_20260618/pair_u64_spi10m_dense.log`
- `capture/pair_byte_rle_20260618/pair_byte_spi10m_dense.log`
- `capture/pair_byte_rle_20260618/pair_u64_dual_entropy_spi10m_dense.log`
- `capture/pair_byte_rle_20260618/pair_u64_spi1m_sparse.log`
- `capture/pair_byte_rle_20260618/pair_byte_spi1m_sparse.log`
- `capture/pair_byte_rle_20260618/pair_u64_dual_entropy_spi1m_sparse.log`

## Results

40MHz x 16ch raw input is about `80 MB/s`. A `~32KB` raw block has about a `404 us` realtime window.

| Scenario | Kernel | Avg / Max | Margin | Encoded Size | Compression |
| --- | --- | --- | --- | --- | --- |
| 10MHz SPI, burst 64B, gap 8b | pair-u64 single | 320 / 368 us | 1.262x | 16764 B | 1.929x |
| 10MHz SPI, burst 64B, gap 8b | pair-u64 dual entropy | 201 / 219 us | 2.009x | 16764 B | 1.929x |
| 10MHz SPI, burst 64B, gap 8b | pair-byte single | 4748 / 4764 us | 0.085x | 16408 B | 1.975x |
| 1MHz SPI, burst 16B, gap 128b | pair-u64 single | 174 / 178 us | 2.321x | 30796 B | 1.050x |
| 1MHz SPI, burst 16B, gap 128b | pair-u64 dual entropy | 156 / 161 us | 2.589x | 30796 B | 1.050x |
| 1MHz SPI, burst 16B, gap 128b | pair-byte single | 3901 / 3920 us | 0.103x | 5862 B | 5.529x |

## Interpretation

Pair-byte RLE does remove the `shift/or` gather, but it is much slower because it changes the inner loop shape:

- pair-u64 processes `group_count / 8` words per pair
- pair-byte processes `group_count` bytes per pair
- pair-byte therefore performs about 8x more feed/compare/branch iterations
- pair-byte also creates far more runs on active SPI lanes

The compression result depends on signal density:

- Dense SPI: pair-byte only slightly improves compression, `1.975x` vs `1.929x`, while becoming about `14.8x` slower than pair-u64 single and about `23.6x` slower than pair-u64 dual/entropy.
- Sparse SPI: pair-byte compresses much better, `5.529x` vs `1.050x`, but is still about `25x` slower than pair-u64 dual/entropy and far outside the 40MHz realtime window.

## Conclusion

Direct pair-byte RLE should not replace the current pair-u64 product path for realtime 16ch 40MHz compression.

The current pair-u64 gather cost is not the dominant issue compared with the extra loop and branch count of byte-granularity RLE. Pair-byte may be useful only as an offline or post-capture compression option for very low-density data, not in the realtime hot path.

Recommended product direction remains:

1. Keep `2ch-pair u64 RLE` as the realtime mixed PRLE kernel.
2. Keep entropy selection at pair/u64 or block level to avoid wasting time on high-entropy lanes.
3. Use bounded raw-buffer capture when entropy is too high for realtime compression.
4. Do not add pair-byte RLE to the realtime encoder unless a later specialized SIMD-like or hardware-assisted implementation changes the cost model.

