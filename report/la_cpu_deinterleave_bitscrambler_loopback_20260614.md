# LA CPU Deinterleave + BitScrambler Loopback Benchmark

Date: 2026-06-14
Base commit: `34cc880 la: document bitscrambler stride reorder feasibility`

## Goal

Evaluate the proposed path:

`PARLIO raw16 sample-major in internal RAM -> CPU split low/high bytes -> BitScrambler TX loopback 8x8 twice`

This is benchmark-only. It does not change normal LA streaming, BitScrambler RX programs, USB aggregation, RAW/RLE/AUTO policy, or host LA frame protocol.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added `la-word-rle-bench --word-path cpu-deinterleave-bs`.

The firmware benchmark:

- Generates synthetic 16-bit sample-major SPI waveform in internal RAM.
- CPU deinterleaves raw16 into low-byte and high-byte 8-bit sample streams.
- Runs existing `la_rx_chmajor_8s_8ch` BitScrambler loopback twice, one pass per byte lane.
- Validates BitScrambler output byte-for-byte against a CPU reference for the real output window.
- Uses 7 dummy input bytes plus 64B-aligned padded loopback buffers to flush the finite loopback pipeline tail.

Important limitation:

The existing 8x8 BitScrambler program outputs 8-sample channel-byte groups. It does not produce one whole contiguous channel-major block per channel. This benchmark measures whether CPU byte-lane split plus BitScrambler local transpose is cheap enough; it is not yet a complete u64 word-RLE pipeline.

## Results

Test waveform:

- `sample_rate_hz=40MHz`
- `active_channels=16`
- synthetic SPI: 4 lanes, `spi_clock=10MHz`, `burst=64B`, `gap=8 bits`
- `word_bits=64`

| Path | Block | Avg total | CPU copy/deint | RLE or BS loopback | Throughput | 40MHz block interval | Margin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU channel-major direct + word RLE | 32KB | 1073us | 719us | 354us RLE | 30.5MB/s | 410us | 0.382x |
| CPU deinterleave + BS loopback | 32KB | 633us | 464us | 164us BS | 51.7MB/s | 410us | 0.647x |

Other observations:

- 256B sanity test passed, but fixed loopback overhead dominates: 75us total.
- 64KB test failed with `ESP_ERR_NO_MEM`, so increasing block size is constrained by internal RAM.
- Loopback output validation passed after adding padded finite-loopback tail flushing.
- BitScrambler loopback alone is fast for this workload: about 199MB/s logical input rate.
- CPU deinterleave remains the dominant cost: about 70.5MB/s.

## Regression

Build passed with `idf.py build`.

Firmware flashed successfully to ESP32-P4.

Normal 5MHz streaming was not modified. Regression behavior:

- First 1s run after final flash showed intermittent `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`.
- Immediate retry passed cleanly:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=5`
  - `comp_ring_high_watermark=19`
  - PC observed about `11.17MB/s`

This matches the existing intermittent streaming pressure pattern; the new code is benchmark-only and is not in the normal LA capture path.

## Conclusion

The CPU byte deinterleave + BitScrambler loopback idea is technically feasible, but it is not sufficient for 40MHz x 16ch real-time compression on the current CPU pipeline.

It improves the 32KB transform benchmark from about 1073us to 633us, but 40MHz x 16ch only allows about 410us per 32KB block. Also, the benchmark does not include final per-channel u64 RLE over a contiguous channel-major buffer.

Recommended next direction:

- Do not pursue this as the primary 16ch 40MHz real-time RLE path.
- Prefer direct DMA/BitScrambler output formats that avoid CPU byte-lane deinterleave entirely.
- If using CPU, investigate a fused strided word-RLE scanner over 8x8 group output, but expect less efficient memory access than true contiguous channel-major.
