# LA Word RLE Channel-Major Direct-Word Benchmark

Date: 2026-06-14

Base commit: `2702925`

## Scope

This patch corrects the synthetic internal-RAM word RLE benchmark semantics:

- Synthetic SPI-like waveform is generated directly in internal RAM.
- No PARLIO RX data is used.
- No PSRAM source data is used.
- `16ch/4s` first combines two 4-sample groups into one byte per channel.
- `8ch/8s` uses the existing one byte per channel BitScrambler model.
- RLE then runs on channel-major byte streams and compares adjacent `u8/u16/u32/u64` words directly.
- The RLE minimum unit is not expanded into bits or nibbles.

The benchmark now reports:

- `copy_*`: raw BitScrambler-model layout to channel-major internal-RAM workspace.
- `rle_only_*`: direct adjacent-word RLE scan over channel-major data.
- `scan_*`: total `copy + rle_only` cost.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

## Implementation Notes

Removed the previous fast path that assembled selected channel words while scanning. That path was not the intended model because it mixed channel extraction with RLE.

Added:

- `hbprobe_la_word_rle_build_8x8_channel_major()`
- `hbprobe_la_word_rle_build_16x4_channel_major()`
- `hbprobe_la_word_rle_scan_channel_major()`
- direct `u8/u16/u32/u64` channel scan helpers

The benchmark allocates two internal RAM buffers:

- synthetic raw input block
- channel-major working block

With a 32KB input block this uses about 64KB internal workspace. A 64KB input block failed with `ESP_ERR_NO_MEM`, so this benchmark currently cannot use larger internal blocks without reducing the two-buffer footprint or moving one buffer elsewhere.

## Test Setup

Command shape:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --rle-layout 16x4|8x8 \
  --sample-rate-hz 40000000 \
  --active-channels 16|8 \
  --spi-clock-hz 10000000 \
  --spi-burst-bytes 64 \
  --spi-gap-bits 8 \
  --word-buffer-bytes 32768 \
  --word-bits 8|16|32|64 \
  --word-iterations 100 \
  --quiet
```

Input rate:

- `16x4`: 40MHz x 16ch = 80,000,000 B/s input, block interval 410us for 32768B.
- `8x8`: 40MHz x 8ch = 40,000,000 B/s input, block interval 820us for 32768B.

## Results

### 16ch / 4-sample groups

| Word | Total avg/max us | Total B/s | RLE-only avg/max us | RLE-only B/s | Copy avg/max us | Margin |
|---|---:|---:|---:|---:|---:|---:|
| u8 | 3415 / 3466 | 9.59 MB/s | 2691 / 2712 | 12.17 MB/s | 723 / 754 | 0.120x |
| u16 | 2030 / 2049 | 16.14 MB/s | 1317 / 1323 | 24.87 MB/s | 712 / 729 | 0.201x |
| u32 | 1366 / 1386 | 23.99 MB/s | 648 / 652 | 50.53 MB/s | 717 / 737 | 0.300x |
| u64 | 1065 / 1084 | 30.74 MB/s | 353 / 358 | 92.64 MB/s | 712 / 728 | 0.384x |

Compression behavior for `u64`:

- RLE channels: 8, mask `0x3333`
- Raw channels: 8, mask `0xcccc`
- Estimated ratio: 1.866x

Conclusion: direct `u64` RLE itself is fast enough for 80MB/s if the data is already channel-major, but the 16ch/4s channel-major conversion on CPU is the bottleneck.

### 8ch / 8-sample groups

| Word | Total avg/max us | Total B/s | RLE-only avg/max us | RLE-only B/s | Copy avg/max us | Margin |
|---|---:|---:|---:|---:|---:|---:|
| u8 | 3096 / 3104 | 10.58 MB/s | 2703 / 2712 | 12.12 MB/s | 393 / 398 | 0.264x |
| u16 | 1712 / 1717 | 19.14 MB/s | 1319 / 1324 | 24.84 MB/s | 393 / 397 | 0.478x |
| u32 | 1040 / 1045 | 31.48 MB/s | 648 / 651 | 50.57 MB/s | 392 / 397 | 0.788x |
| u64 | 746 / 752 | 43.91 MB/s | 353 / 357 | 92.72 MB/s | 392 / 397 | 1.099x |

Compression behavior for `u64`:

- RLE channels: 4, mask `0x0033`
- Raw channels: 4, mask `0x00cc`
- Estimated ratio: 1.867x

Conclusion: `8ch/8x8 + u64` passes the 40MHz x 8ch realtime target in this internal-RAM synthetic benchmark.

## Build And Hardware Checks

Build:

- `idf.py build`: passed

Flash:

- Flashed successfully via ESP32-P4 ROM loader.

Normal 5MHz streaming regression:

- Run 1: `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`
- Run 2: `rx_overflow=0`, `comp_overflow=30`, `usb_overflow=0`
- Run 3 after delay: clean, `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`

This matches the previously observed intermittent normal-stream queue pressure. This patch does not touch the normal PARLIO/RAW/USB streaming path.

## Conclusions

Direct word RLE is not the main problem when using large words:

- `u64` direct RLE reaches about 92MB/s over internal channel-major data.
- That is enough for 40MHz x 16ch raw input rate in isolation.

The current blocker for 16ch realtime is the channel-major conversion:

- `16ch/4s` conversion is about 46MB/s.
- `16ch/4s u64 total` reaches only about 30.7MB/s.
- The 410us realtime budget is missed by about 2.6x.

For a practical 16ch 40MHz realtime compressed path, the next design should avoid CPU channel-major conversion:

1. Make BitScrambler emit larger channel-major blocks directly if feasible.
2. Use an 8ch/8x8-style frontend for high-speed RLE modes.
3. Fuse conversion and RLE only if the fused loop still compares full `u8/u16/u32/u64` words and does not expand word contents as the RLE unit.
4. Consider FPGA/front-end assist for 16ch channel-major formation if P4 CPU must also handle SWD/bridge tasks.

