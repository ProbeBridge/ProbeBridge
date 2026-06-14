# LA internal word-RLE SPI benchmark - 2026-06-14

## Scope

This round changed `la-word-rle-bench` into a pure firmware synthetic benchmark:

- No PARLIO RX is started.
- No BitScrambler hardware input is used.
- No PSRAM capture payload is used.
- Firmware generates a dense SPI-like waveform directly into an internal RAM raw buffer.
- Word-RLE scans that internal RAM buffer only.

This matches the intended future hot path assumption:

`PARLIO RX -> BitScrambler -> internal RAM work buffer -> compression -> PSRAM compressed ring`

The benchmark uses word-value RLE: each 8/16/32/64-bit channel word is compared as a whole value. It does not inspect or expand bits inside the word.

## Files Changed

- `code/hbprobe/main/la_rx_chmajor_8s_8ch.bsasm`
- `code/hbprobe/main/CMakeLists.txt`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added benchmark-only support for:

- `16ch/4s` layout: current 16-channel 4-sample nibble-pack model.
- `8ch/8s` layout: 8-channel byte-per-channel, 8 samples per group model.
- Internal synthetic SPI waveform generation with configurable:
  - sample rate
  - active channels
  - SPI clock
  - burst bytes
  - gap bits
  - internal raw block bytes
  - word size

The host command is:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-word-rle-bench \
  --rle-layout 16x4 \
  --sample-rate 40000000 \
  --active-channels 16 \
  --spi-clock-hz 10000000 \
  --spi-burst-bytes 64 \
  --spi-gap-bits 8 \
  --word-buffer-bytes 32768 \
  --word-bits 64 \
  --word-iterations 50
```

The current kernel is a C prototype. It processes group-major internal RAM in a single pass and maintains per-channel RLE state.

## 16ch/4s Result

Configuration:

- 40 MHz sample rate
- 16 channels
- 4 SPI lanes: each lane uses CS/SCK/MOSI/MISO
- 10 MHz SPI clock
- 64-byte bursts, 8-bit gap
- 32 KiB internal raw buffer

| Word | RLE payload | Ratio | RLE channels | Raw channels | Avg scan | Scan rate | Realtime margin |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 8 bit | 16880 B | 1.952x | 8 | 8 | 10016 us | 3.27 MB/s | 0.028x |
| 16 bit | 16992 B | 1.939x | 8 | 8 | 8202 us | 4.00 MB/s | 0.034x |
| 32 bit | 17176 B | 1.918x | 8 | 8 | 7317 us | 4.48 MB/s | 0.038x |
| 64 bit | 17656 B | 1.866x | 8 | 8 | 6701 us | 4.89 MB/s | 0.042x |

For 40 MHz x 16ch, raw input is 80 MB/s. A 32768-byte block arrives in about 285 us. The current C prototype needs 6701 us even at the fastest tested word size, so it is not realtime.

## 8ch/8s Result

Configuration:

- 40 MHz sample rate
- 8 channels
- 2 SPI lanes
- 10 MHz SPI clock
- 64-byte bursts, 8-bit gap
- 32 KiB internal raw buffer

| Word | RLE payload | Ratio | RLE channels | Raw channels | Avg scan | Scan rate | Realtime margin |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 8 bit | 16792 B | 1.957x | 4 | 4 | 7136 us | 4.59 MB/s | 0.061x |
| 16 bit | 16912 B | 1.943x | 4 | 4 | 5389 us | 6.08 MB/s | 0.081x |
| 32 bit | 17100 B | 1.921x | 4 | 4 | 4477 us | 7.32 MB/s | 0.097x |
| 64 bit | 17596 B | 1.867x | 4 | 4 | 3947 us | 8.30 MB/s | 0.110x |

For 40 MHz x 8ch, raw input is 40 MB/s. A 32768-byte block arrives in about 437 us. The current prototype is still not realtime.

## Normal LA Regression

Build passed:

```bash
idf.py build
```

The firmware was flashed and tested on the P4.

Normal 5 MHz streaming was run twice:

- First run: `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`.
- Retry: clean run with `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`.

This patch did not intentionally change normal LA streaming, but the existing 5 MHz path still shows intermittent queue pressure.

## Conclusion

The benchmark now tests the intended memory domain: synthetic SPI raw data in internal RAM. It confirms that the current generic C word-RLE prototype is far too slow for 40 MHz x 16ch realtime compression.

The bottleneck is not PSRAM and not PARLIO. The measured bottleneck is the current generic word assembly/RLE accounting path.

Next recommended patch:

- Add specialized 32-bit and 64-bit kernels instead of generic `uint64_t` code for all word sizes.
- Add early raw fallback per channel. MOSI/MISO high-entropy channels should stop RLE trial quickly.
- Keep RLE only on low-entropy channels such as CS and often SCK.
- Put hot kernels in IRAM and unroll the 16ch/4s channel-pair loops.
- Benchmark the real target as `internal raw block -> compressed frame to PSRAM`, with RLE skipped for raw-selected channels.

