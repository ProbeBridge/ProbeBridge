# 16ch realtime word-RLE benchmark

Base commit: `0fc17c9 la: benchmark cpu deinterleave bitscrambler loopback`

## Scope

This patch is benchmark-only. It does not change the normal PARLIO no-gap
streaming path, USB aggregation, host LA frame protocol, BitScrambler program,
or production RAW/RLE/AUTO policy.

The goal was to test whether ESP32-P4 CPU can run 16-channel realtime RLE at
40 MHz sample rate when the input is the current 16ch/4-sample BitScrambler
group-major format in internal RAM.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implemented benchmark paths

Added host-selectable `la-word-rle-bench --word-path` modes:

- `dma2d-4bpp-gather`
- `dma2d-pair-gather`
- `group-word-direct`
- `group-word-direct-dual`
- `group-word-direct-dual-entropy`

The final useful path is `group-word-direct-dual-entropy`:

1. Treat the 16ch/4-sample group-major raw block as the source format.
2. Estimate low-entropy channels from a short prefix.
3. Run word-RLE only on selected low-entropy channels.
4. Count high-entropy channels as raw output.
5. Split channel-pair ranges across two CPU cores.
6. Compare adjacent u64 logical words using split u32 lo/hi values to avoid
   expensive RV32 64-bit compare/codegen.

This benchmark currently computes payload sizes and stats. It does not yet emit
the final mixed raw/RLE production frame into the PSRAM ring.

## DMA2D / macroblock result

DMA2D was tested as a possible hardware gather/transpose helper:

- `dma2d-4bpp-gather`: timed out with `ESP_ERR_TIMEOUT`; the 0.5 byte/pixel
  single-column gather shape is not usable through the current driver path.
- `dma2d-pair-gather`: produced correct output but was far too slow. A 16KB
  block was about 2.5ms, dominated by column gather overhead.
- DMA2D macroblock mode is image macroblock ordering, not an arbitrary
  16-channel transpose. It may still be useful through PPA/GRAY8 experiments,
  but it is not the first implementation path for 16ch realtime RLE.

## Benchmark table

Synthetic input:

- layout: `16x4`
- active channels: `16`
- SPI scenario: 4 independent SPI-like lanes, 10 MHz SPI clock, 64B bursts,
  8 bit-times gap
- sample rate target: 40 MHz
- raw input rate: 80,000,000 B/s

| Path | Block | Avg us | Max us | 40MHz block interval | Margin | Result |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| channel-major direct, RLE only | 32KB | 354 | n/a | 410 | 1.16x | RLE itself is fast enough if input is already channel-major |
| group-word-direct, single core | 32KB | 927 | 947 | 410 | 0.44x | Not enough |
| group-word-direct-dual | 32KB | 493 | 527 | 410 | 0.83x | Close, still not enough |
| group-word-direct-dual-entropy | 32KB | 331 | 367 | 410 | 1.24x | Pass |
| group-word-direct-dual-entropy | 64KB | 612 | 622 | 820 | 1.34x | Pass |

Latest measured 32KB result:

- `scan_avg_us=331`
- `scan_max_us=367`
- `scan_bytes_per_sec=98,907,334`
- `block_interval_us=410`
- `realtime_margin_x1000=1238`
- `rle_channel_mask=0x3333`
- `raw_channel_mask=0xcccc`
- estimated mixed payload: `17656B`
- raw payload estimate: `32960B`
- compression ratio: `1.866x`

Latest measured 64KB result:

- `scan_avg_us=612`
- `scan_max_us=622`
- `scan_bytes_per_sec=106,980,084`
- `block_interval_us=820`
- `realtime_margin_x1000=1339`
- `rle_channel_mask=0x3333`
- `raw_channel_mask=0xcccc`
- estimated mixed payload: `35192B`
- raw payload estimate: `65728B`
- compression ratio: `1.867x`

## Build and regression

Build:

- `idf.py build`: pass
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- firmware size: `0xc0fa0`, app partition free: `0x3f060`

Normal streaming regression:

- `la-capture-pattern --sample-rate 5000000 --seconds 0.3`: clean
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=5/8`
  - `comp_ring_high_watermark=10/32`
- `la-capture --sample-rate 5000000 --seconds 1`: not clean in this run
  - `rx_overflow=6`
  - `comp_overflow=220`
  - `usb_overflow=0`

The dirty 1s result is still the existing normal streaming encode/queue
pressure mode. The benchmark code is not entered by normal streaming, but this
confirms that the current production streaming path remains fragile at longer
continuous runs.

## Conclusion

The CPU is fast enough for the target compression stage if we avoid full
channel-major materialization and do not RLE high-entropy channels.

For the tested dense SPI-like workload, 16ch 40MHz realtime RLE becomes feasible
with:

- internal RAM input buffer
- direct group-major word scanner
- two-core split over channel pairs
- prefix entropy decision
- raw fallback for high-entropy channels
- u64 logical words represented as u32 lo/hi in the hot path

This supports the intended production direction:

`PARLIO RX -> BitScrambler -> internal RAM block -> dual-core mixed raw/RLE encoder -> PSRAM ring`

## Remaining work

1. Convert this benchmark scanner into a production encoder that writes actual
   mixed raw/RLE frames into the PSRAM ring.
2. Keep the PARLIO/BitScrambler output buffer in internal RAM; do not copy from
   PSRAM into the encoder hot path.
3. Choose a realistic internal ping-pong block size. 64KB has better timing
   margin, but current general firmware internal RAM fragmentation can prevent
   large contiguous allocations after other workflows.
4. Validate with real PARLIO input and USB disabled, then with PSRAM ring write,
   then with host readout.
5. Investigate PPA/GRAY8 or other hardware reorder paths only as a secondary
   optimization; DMA2D gather is not currently promising.
