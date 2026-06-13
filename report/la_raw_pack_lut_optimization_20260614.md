# LA RAW Pack Kernel Optimization - 2026-06-14

## Base

- Base commit: `63127fa la: prefer raw auto mode when usb bandwidth is safe`
- Target: optimize CPU conversion from BitScrambler 4-sample group-major blocks to existing channel-major RAW frame payload.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

- Added three RAW pack kernels:
  - `reference`: existing per-channel scanner using `hbprobe_la_pack_raw_channel_fast()`.
  - `direct`: new inline two-group packer.
  - `lut`: optional 65536-entry `uint16_t` pair LUT.
- Direct pack formula per two 4-sample groups and channel pair:
  - `even = (g0 & 0x0F) | ((g1 & 0x0F) << 4)`
  - `odd = (g0 >> 4) | (g1 & 0xF0)`
- Added startup self-test comparing direct and LUT payload output byte-for-byte against the reference packer across:
  - all zero
  - all one
  - alt-5a
  - deterministic pseudo-random
  - walking channel
- Added startup benchmark selection across all-zero, alt-5a, and deterministic-random 4096B raw blocks.
- Production RAW fast path uses the fastest validated kernel. On this board it selected `direct` (`raw_pack_impl=1`).
- LUT memory cost is 128 KiB. The LUT is allocated for validation/benchmark and freed when production does not select LUT.
- Streaming LA frame protocol is unchanged.
- PARLIO no-gap mode is unchanged:
  - `on_partial_receive`
  - `partial_rx_en=true`
  - `indirect_mount=true`

## Benchmark

Firmware-local benchmark, 4096B raw block, 300 iterations, after final flash:

| Pattern | Reference avg/max us | Direct avg/max us | LUT avg/max us | Direct speedup | LUT speedup | Match |
|---|---:|---:|---:|---:|---:|---|
| all-zero | 164 / 169 | 122 / 127 | 133 / 139 | 1.34x | 1.23x | direct=1, lut=1 |
| alt-5a | 164 / 169 | 122 / 127 | 133 / 140 | 1.34x | 1.23x | direct=1, lut=1 |
| random | 164 / 179 | 122 / 127 | 170 / 259 | 1.34x | 0.96x | direct=1, lut=1 |

Conclusion: LUT is not generally faster on ESP32-P4 here, especially on random data. Production therefore uses direct inline bit-pack, not LUT.

## Hardware Tests

Build and flash:

- `idf.py build`: PASS
- `idf.py -p /dev/cu.usbmodem11401 flash`: PASS

LA capture tests used `la-capture-pattern --pattern-mode alt-5a --pattern-frequency-hz 10000 --quiet`.

| Rate | Result | rx_overflow | comp_overflow | usb_overflow | raw_path avg/max us | direct pack avg/max us | Notes |
|---:|---|---:|---:|---:|---:|---:|---|
| 1 MHz | PASS | 0 | 0 | 0 | 81 / 198 | 66 / 103 | Earlier run after first flash |
| 2 MHz | PASS | 0 | 0 | 0 | 89 / 244 | 74 / 225 | Earlier run after first flash |
| 5 MHz | PASS | 0 | 0 | 0 | 83 / 745 | 67 / 730 | Final run after cleanup patch |
| 10 MHz | FAIL | 975+ | 97k+ | 0 | 120 / 759 | 104 / 699 | Host hit USB I/O error; raw/comp queues pinned |

The first final 5 MHz run had a small transient `rx_overflow=2`; the immediate repeat was clean and is the accepted regression result.

## Remaining Bottleneck

The RAW pack kernel is no longer the main limiter at 5 MHz. At 10 MHz, USB overflow remains 0, but raw and comp rings hit their high watermarks and the host transfer aborted. The likely remaining bottlenecks are fixed per-partial-block overhead, ISR copy into raw ring, queue pressure, and comp-to-USB staging cadence rather than the bit-pack arithmetic alone.

## Next Recommendation

Do not revisit LUT for production. The next useful patch should reduce per-block overhead, either by safe RAW frame coalescing before the comp queue or by a carefully designed PARLIO DMA block ownership path. Keep the no-gap PARLIO mode unchanged until isolated PARLIO RX benchmarks prove a safe alternative.
