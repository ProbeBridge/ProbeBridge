# LA pair-word RLE benchmark

Date: 2026-06-15
Base commit: `15e3c71 la: add production mixed word rle encoder`

## Goal

Evaluate whether 16ch/4-sample BitScrambler output can be RLE-compressed faster by treating each existing 2-channel pair byte as one merged logical lane, instead of splitting low/high nibbles into separate per-channel words on the P4.

This is a benchmark-only change. Normal LA streaming, production RAW/RLE/AUTO policy, host LA frame protocol, and BitScrambler program were not changed.

Changed files:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

New `la-word-rle-bench` paths:

- `pair-word-direct`
- `pair-word-direct-dual-entropy`

The pair mode treats the 16ch/4s group-major layout as eight 2ch lanes:

```text
raw[group * 8 + pair] = 4 samples of even channel in low nibble
                      + 4 samples of odd channel in high nibble
```

For `word_bits=64`, one pair word is eight consecutive group bytes from the same pair lane. That represents 32 sample times across two channels, packed as the original 2ch merged byte stream. The benchmark does not split nibbles while scanning.

The final fast path is:

1. Sample a small prefix to decide which pair lanes are worth RLE.
2. Mark high-entropy pairs as RAW without scanning the full block.
3. Scan only low-entropy pair lanes with a 64-bit unrolled gather.
4. In the dual path, split pair lanes 0-3 and 4-7 across two worker tasks.

The host output labels `rle_channel_count/raw_channel_count` as `pairs` for pair paths. The existing USB benchmark info struct is reused; masks use low 8 bits for pair lanes.

## Build

Commands:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
idf.py build
idf.py -p /dev/cu.usbmodem11101 flash
```

Result:

- Python syntax check: pass
- firmware build: pass
- flash to ESP32-P4: pass
- app binary size after final build: `0xc22b0`, 24% app partition free

## Benchmark Setup

Common command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --rle-layout 16x4 \
  --word-bits 64 \
  --word-buffer-bytes 32768 \
  --word-iterations 10 \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --spi-clock-hz 10000000 \
  --spi-burst-bytes 64 \
  --spi-gap-bits 8 \
  --timeout-ms 30000
```

The 32 KiB block interval for 40MHz x 16ch is about `410 us`.

## Results

| Path | Avg / max scan | Throughput | Realtime margin | RLE lanes | RAW lanes | Ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| per-channel `group-word-direct-dual-entropy` | 333 / 364 us | 98.25 MB/s | 1.231x | 8 channels, `0x3333` | 8 channels, `0xcccc` | 1.866x |
| pair `pair-word-direct` | 326 / 350 us | 100.30 MB/s | 1.257x | 4 pairs, `0x55` | 4 pairs, `0xaa` | 1.930x |
| pair `pair-word-direct-dual-entropy` | 209 / 258 us | 156.56 MB/s | 1.961x | 4 pairs, `0x55` | 4 pairs, `0xaa` | 1.930x |

Compared with the current per-channel dual entropy path:

- pair dual is about `333 / 209 = 1.59x` faster by average scan time.
- realtime margin improves from `1.23x` to `1.96x`.
- estimated compression ratio improves slightly from `1.866x` to `1.930x` on this SPI-density synthetic waveform.

The compression ratio did not get worse in this test because pair lanes `0,2,4,6` are low entropy and pair lanes `1,3,5,7` are high entropy, so the entropy selector cleanly chooses mixed pair RAW/RLE.

## Interpretation

2ch pair-RLE is viable when the host/protocol can accept pair-coded frames and split pair lanes on the PC. The speed gain is real only when the pair path also uses entropy selection; scanning high-entropy pair lanes wastes most of the benefit.

The best tested pair path still runs fully in internal RAM on synthetic data. It does not by itself solve the production 40MHz continuous streaming problem, because the production pipeline still has:

- about 2048-byte PARLIO partial callbacks,
- ISR/raw-ring copy,
- per-partial encode scheduling,
- queue pressure at startup and high rates.

But this result is strong enough to justify a production `PAIR_WORD_RLE` frame mode for high-speed captures.

## Regression

Normal 5MHz streaming was tested after flashing:

| Run | rx_overflow | comp_overflow | usb_overflow | Notes |
| --- | ---: | ---: | ---: | --- |
| first run | 6 | 0 | 0 | known startup transient, same pattern as previous reports |
| warm retry | 0 | 0 | 0 | clean |

Warm retry highlights:

- `raw_path_avg_us=83`
- `raw_direct_pack_avg_us=66`
- `raw_ring_high_watermark=5/8`
- `comp_ring_high_watermark=9/32`
- PC throughput about 11.17 MB/s

## Recommendation

Add a production `PAIR_WORD_RLE` frame mode next:

- frame records should identify pair id and original channel pair,
- pair payload should be `u64 + varint(run_count)` records, or pair RAW bytes for high-entropy lanes,
- PC decoder should split pair bytes into the two logical channels,
- pin mapping should prefer stable pair placement for protocols, for example keeping `CS/SCK` or other correlated signals in the same pair where useful.

Keep the per-channel WORD_RLE mode too. It gives better isolation when one low-entropy signal is paired with a high-entropy signal, and it preserves the current per-channel frame semantics.
