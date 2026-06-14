# LA Internal-RAM RLE SPI Benchmark - 2026-06-14

## Scope

Goal: evaluate whether the current ESP32-P4 firmware, running at the existing 360 MHz CPU setting, can handle a 40 MHz 16-channel LA workload shaped like four dense SPI buses and encode it with RLE into a PSRAM buffer.

This patch adds a benchmark-only vendor command. It does not change the production PARLIO path, BitScrambler program, USB streaming path, RAW/RLE/AUTO policy, or host LA frame protocol.

Files changed:

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Benchmark Implementation

New host command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-rle-bench \
  --rle-layout 16x4 \
  --active-channels 16 \
  --sample-rate-hz 40000000 \
  --spi-clock-hz 10000000 \
  --iterations 100 \
  --spi-burst-bytes 64 \
  --spi-gap-bits 8 \
  --psram-buffer-bytes 1048576
```

New vendor requests:

- `HBPROBE_REQ_LA_RLE_BENCH_CONFIG = 0x52`
- `HBPROBE_REQ_LA_RLE_BENCH = 0x53`

Memory path:

- Synthetic BitScrambler-format raw block allocated in internal RAM.
- RLE/adaptive raw-fallback frame scratch allocated in internal RAM.
- Encoded frame copied to a PSRAM ring buffer each iteration.
- Timing reports RLE time, PSRAM write time, and total time.

The benchmark uses adaptive per-channel RLE with early raw fallback: once a channel's RLE stream cannot beat the channel raw payload size, that channel is packed as raw. This is a benchmark for a practical high-rate adaptive RLE path, not a literal test of the older full-scan RLE production path.

## SPI Waveform Model

Channel mapping for dense SPI:

| SPI lane | CS | SCK | MOSI | MISO |
| --- | ---: | ---: | ---: | ---: |
| 0 | ch0 | ch1 | ch2 | ch3 |
| 1 | ch4 | ch5 | ch6 | ch7 |
| 2 | ch8 | ch9 | ch10 | ch11 |
| 3 | ch12 | ch13 | ch14 | ch15 |

Default waveform:

- Sample rate: 40 MHz.
- SPI clock: 10 MHz.
- 4 samples per SPI bit, 2 samples per SCK half-cycle.
- 64 bytes per CS-low burst.
- 8 SPI-bit idle gap between bursts.
- MOSI/MISO use deterministic pseudo-random byte streams.

Expected codec behavior:

- CS has very low transition density, so RLE/edge is useful.
- SCK toggles every half bit and should use raw or a clock codec, not RLE.
- MOSI/MISO depend on payload entropy; high-density data often falls back to raw.

## Layouts Tested

### Current `16x4` BitScrambler Layout

The current program emits 8 bytes per 4 samples:

- 16 channels.
- Each channel contributes 4 bits per group.
- Channel pairs share one byte:
  - byte0: ch0 low nibble, ch1 high nibble.
  - byte1: ch2/ch3.
  - ...
  - byte7: ch14/ch15.

At 40 MHz, a 4096-byte raw block represents 2048 samples, so the real-time block budget is about 51.2 us.

For 9-15 active channels, the current scrambler still emits the full fixed 16-channel 8-byte group. In other words, the PARLIO/BitScrambler input to CPU remains 80 MB/s at 40 MHz even if only 9, 12, or 15 channels are enabled. Only the logical output payload shrinks.

### Modeled `8x8` Layout

The modeled layout emits 8 bytes per 8 samples:

- 8 channels.
- One byte per channel per 8-sample group.
- A 4096-byte raw block represents 4096 samples.

At 40 MHz, the block budget is about 102.4 us. This is a model for a future <=8-channel scrambler program, not the current hardware program.

For 9-15 channels, `8x8` is not sufficient by itself. Options are:

- Keep current 16x4 for 9-16 channels.
- Use two 8x8 lanes for 16 channels, if the pipeline can support it.
- Add active-channel packed BitScrambler programs: 9-15 bytes per 8 samples for 9-15 channels.

## Results

All RLE benchmark results use internal RAM for raw/scratch and copy the encoded output into a 1 MB PSRAM ring.

| Layout | Channels | Raw input B/s | Active raw B/s | Encoded B/s | Ratio | Budget | Total avg/max | RLE avg/max | PSRAM write avg/max | Pass |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 16x4 | 16 | 80.0 MB/s | 80.0 MB/s | 64.7 MB/s | 1.308x | 52 us | 2744/2791 us | 2709/2745 us | 33/49 us | no |
| 8x8 | 8 | 40.0 MB/s | 40.0 MB/s | 31.4 MB/s | 1.319x | 103 us | 2109/2141 us | 2072/2097 us | 35/48 us | no |
| 16x4 | 9 | 80.0 MB/s | 45.0 MB/s | 33.1 MB/s | 1.451x | 52 us | 1537/1551 us | 1530/1543 us | 5/7 us | no |
| 16x4 | 12 | 80.0 MB/s | 60.0 MB/s | 48.8 MB/s | 1.307x | 52 us | 2047/2064 us | 2037/2054 us | 7/10 us | no |
| 16x4 | 15 | 80.0 MB/s | 75.0 MB/s | 59.5 MB/s | 1.335x | 52 us | 2511/2515 us | 2500/2506 us | 9/12 us | no |

Reference RAW pack result after this firmware flash:

| Pattern | RAW direct avg/max |
| --- | ---: |
| random | 123/127 us |
| alt-5a | 123/128 us |

Normal 5 MHz streaming regression:

- First run: `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`.
- Retry: clean, `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`.
- Retry raw direct pack: avg 68 us, max 598 us.

Build and flash:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass.
- `idf.py build`: pass.
- `idf.py -p /dev/cu.usbmodem11101 flash`: pass.

## Interpretation

The bottleneck is RLE CPU work, not PSRAM write bandwidth.

For the key 16x4/16ch/40MHz case:

- Required block interval: about 51.2 us.
- Measured RLE+PSRAM total: 2744 us average.
- Measured RLE alone: 2709 us average.
- PSRAM write is only 33 us average.
- Effective real-time margin: 0.018x.

The current bit-wise RLE approach is therefore about 53x too slow for 40 MHz x 16ch dense SPI.

The modeled 8x8 layout helps because it doubles samples per 4096-byte block and halves input bandwidth for 8 channels, but bit-wise RLE is still about 20x too slow at 40 MHz.

## Sampling Rate and Channel Count Relationship

For current 16x4:

```text
BitScrambler input B/s = sample_rate_hz * 2
block_samples = 2048 for a 4096-byte raw block
block_budget_us = 2048 / sample_rate_hz
```

At 40 MHz, this means 80 MB/s input and only 51.2 us per block.

For modeled 8x8:

```text
BitScrambler input B/s = sample_rate_hz * 1
block_samples = 4096 for a 4096-byte raw block
block_budget_us = 4096 / sample_rate_hz
```

At 40 MHz, this means 40 MB/s input and 102.4 us per block.

For SPI decoding quality:

- 40 MHz sample / 10 MHz SPI gives 4 samples per SPI bit, which is a reasonable minimum for robust LA display.
- 40 MHz sample / 20 MHz SPI gives only 2 samples per SPI bit and is edge-fragile.
- Higher SPI density worsens RLE because SCK and random data channels approach raw entropy.

## Conclusion

On ESP32-P4 at the current 360 MHz CPU setting, the tested internal-RAM bit-wise RLE benchmark cannot meet 40 MHz x 16ch dense SPI real-time compression into PSRAM.

The current 16x4 scrambler layout also does not reduce front-end CPU input bandwidth for 9-15 channels. It is still a fixed 16-channel layout.

For the product target, do not plan on generic per-sample RLE as the high-rate codec. The next implementation should use:

1. A byte/nibble entropy estimator per channel, not full bit-wise RLE trial.
2. Fast raw fallback for high-entropy MOSI/MISO.
3. Clock codec or raw for SCK.
4. Edge/RLE only for CS and other low-entropy channels.
5. A future BitScrambler layout that emits byte-aligned channel-major groups:
   - <=8ch: 8x8 is useful.
   - 9-15ch: active packed 9-15 bytes per 8 samples is preferable if feasible.
   - 16ch: 16 bytes per 8 samples would be better for CPU codecs than current pair-nibble 16x4.

If 40 MHz x 16ch compressed streaming is still required with arbitrary dense traffic, compression should move closer to the front end, likely FPGA or a much more specialized hardware-assisted codec path.
