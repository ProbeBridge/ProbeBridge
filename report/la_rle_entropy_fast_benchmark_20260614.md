# LA RLE Entropy-Fast Benchmark - 2026-06-14

## Scope

Base commit: `41e250e docs: analyze la rle optimization options`

Goal: add a benchmark-only codec path to check whether unit-level RLE plus an entropy-first RAW decision can materially reduce CPU time for 40 MHz SPI-like LA data.

This patch does not change the production PARLIO capture path, BitScrambler program, normal LA streaming policy, USB aggregation, or host LA frame protocol.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_rle_entropy_fast_benchmark_20260614.md`

## Implementation

The existing bitwise benchmark path is retained as `--rle-impl bitwise`.

New host option:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-rle-bench --rle-impl entropy-fast
```

New firmware benchmark config selector:

- selector `8`: codec implementation
  - `0`: bitwise baseline
  - `1`: entropy-fast

New `entropy-fast` behavior:

1. Convert each channel access to a unit:
   - `16x4`: one 4-bit nibble = 4 samples for one channel.
   - `8x8`: one byte = 8 samples for one channel.
2. Use small LUTs for unit metadata:
   - first bit
   - last bit
   - transition count from previous level
   - all-same flag
3. Sample up to 128 units per channel for a cheap entropy estimate.
4. Force RAW if:
   - mixed-unit density is high, or
   - estimated run count is at least 75% of raw channel payload length.
5. Run unit-level RLE only for channels not forced RAW.

For the dense SPI scenario, this naturally classifies:

- CS channels as RLE.
- SCK/MOSI/MISO channels as RAW.

## Status Fields Added

The LA RLE benchmark status now appends:

- `codec_impl`
- `entropy_sample_units`
- `entropy_raw_channel_count`
- `entropy_raw_channel_mask`
- `unit_rle_channel_count`
- `unit_rle_channel_mask`
- `unit_rle_mixed_unit_count`
- `unit_rle_transition_count`
- `entropy_estimated_runs_max`
- `entropy_estimated_runs_min`

## Build and Flash

Commands:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
. /Users/franklong/esp/esp-idf/export.sh >/dev/null && idf.py build
. /Users/franklong/esp/esp-idf/export.sh >/dev/null && idf.py -p /dev/cu.usbmodem11101 flash
```

Results:

- Python syntax check: pass.
- Firmware build: pass.
- Flash to ESP32-P4 over `/dev/cu.usbmodem11101`: pass.

Build warning note: ESP-IDF still reports existing out-of-date `esp_wifi/lib` and `openthread/lib` submodule warnings. They are unrelated to this patch.

## Benchmark Results

All tests used:

- sample rate: 40 MHz
- SPI clock: 10 MHz
- burst: 64 bytes
- gap: 8 SPI bit times
- iterations: 100
- PSRAM ring: 1 MiB

### 16x4, 16 Channels

| Impl | RLE avg/max | PSRAM avg/max | Total avg/max | Margin | Frame | Ratio | Channel decision |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| bitwise | 2546/2568 us | 34/48 us | 2582/2610 us | 0.019x | 3314 B | 1.308x | RLE `0x9955`, RAW `0x66aa` |
| entropy-fast | 668/671 us | 35/51 us | 705/721 us | 0.072x | 3320 B | 1.306x | RLE `0x1111`, RAW `0xeeee` |

Interpretation:

- `entropy-fast` is about 3.7x faster than bitwise for the same waveform.
- It correctly avoids RLE on SCK/MOSI/MISO.
- It still misses the 52 us/block real-time target by about 13.5x.

The result means full RLE trial was a major problem, but not the only one. The remaining cost is now dominated by current frame construction and RAW fallback packing/copying in the benchmark format.

### 8x8, 8 Channels

| Impl | RLE avg/max | PSRAM avg/max | Total avg/max | Margin | Frame | Ratio | Channel decision |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| entropy-fast | 294/298 us | 35/49 us | 331/345 us | 0.309x | 3226 B | 1.314x | RLE `0x0011`, RAW `0x00ee` |

Interpretation:

- 8x8 improves substantially because it halves front-end input for <=8 channels and gives byte-aligned units.
- It still does not meet 40 MHz real-time with the current frame/raw fallback model.

## Normal LA Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 1 --timeout-ms 10000 --quiet
```

Results:

- First run: intermittent `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`.
- Retry: clean:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_direct_pack_avg/max=66/265 us`
  - observed PC throughput about 11.17 MB/s

This matches the previously observed first-run intermittent queue pressure pattern. The patch does not touch normal LA streaming code.

## Conclusion

The benchmark confirms the earlier analysis:

- Avoiding RLE trial on high-entropy channels is necessary.
- Unit-level RLE is much better than per-bit RLE.
- But this alone is not enough for 40 MHz x 16ch real-time compression on P4.

For 16x4/16ch dense SPI, the path improved from 2582 us/block to 705 us/block, while the budget is about 52 us/block.

The remaining work must attack the format/pipeline cost, not just the RLE decision:

1. Pre-classify channels once and pack all RAW channels in one pass, instead of per-channel fallback packing.
2. Add a benchmark frame format that can store high-entropy channels as BitScrambler group-major RAW without converting every channel to the current LA frame format.
3. Add a `16x8` BitScrambler program so all channels are byte-aligned per 8 samples.
4. Add a protocol-aware SPI codec:
   - CS: edge/RLE
   - SCK: clock descriptor
   - MOSI/MISO: RAW or byte-pattern codec
5. Consider dual-core pipeline only after the single-block codec is below the block interval or close to it.

The immediate next patch should benchmark a `spi-aware/group-raw` format. If that still cannot approach 52 us/block, 40 MHz x 16ch continuous compression should move to FPGA or remain a bounded raw-buffer feature on P4.
