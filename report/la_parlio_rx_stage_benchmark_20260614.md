# LA PARLIO RX Stage Benchmark - 2026-06-14

## Base

- Base commit: `c6e5f45 la: optimize raw channel pack with lookup table`
- Scope: add isolated PARLIO RX benchmarks only.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

- Added `PARLIO_RX_COUNT_ONLY` benchmark mode.
  - ISR only counts partial callbacks and received bytes.
  - No raw ring enqueue.
  - No encode.
  - No comp blocks.
  - No LA USB IN data.
- Added `PARLIO_RX_MEMCPY_ONLY` benchmark mode.
  - ISR copies `edata->data` into the existing internal raw block ring.
  - Raw blocks are recycled by circular index.
  - No encode queue.
  - No RLE/RAW pack.
  - No LA USB IN data.
- Added host command:
  - `hbprobe_bulk.py la-bench-rx --mode count|memcpy --sample-rate <hz> --seconds <s> [--quiet]`
- Added LA status fields:
  - `partial_bytes_total`
  - `isr_memcpy_bytes_total`
  - `bench_mode`
  - `partial_bytes_per_sec`
  - `benchmark_raw_overflow`
  - `callback_avg_us`
  - `callback_max_us`

## No-Gap Mode Confirmation

The benchmark starts PARLIO RX through the same no-gap setup as normal LA capture:

- `on_partial_receive = hbprobe_la_parlio_partial_cb`
- `partial_rx_en = true`
- `indirect_mount = true`

No changes were made to:

- BitScrambler program
- USB aggregation policy
- RLE/RAW/AUTO policy
- host LA frame protocol
- `on_receive_done` / rearm behavior

## Build And Flash

- `idf.py build`: PASS
- `idf.py -p /dev/cu.usbmodem11401 flash`: PASS

## Benchmark Results

| Mode | Rate | Result | callbacks/s | partial B/s | memcpy B/s | rx_overflow | benchmark_raw_overflow | callback avg/max us |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| count-only | 5 MHz | PASS | 4865 | 9,964,746 | 0 | 0 | 0 | 0 / 0 |
| count-only | 10 MHz | PASS | 9753 | 19,976,163 | 0 | 0 | 0 | 0 / 0 |
| memcpy-only | 5 MHz | PASS | 4877 | 9,988,976 | 9,988,976 | 0 | 0 | 5 / 12 |
| memcpy-only | 10 MHz | PASS | 9751 | 19,970,102 | 19,970,102 | 0 | 0 | 5 / 5 |

`callback_avg_us=0` in count-only means the measured average is below 1 us with the current integer-us status field.

## 5 MHz Full Capture Regression

Command: `la-capture-pattern --sample-rate-hz 5000000 --seconds 1 --pattern-mode alt-5a --pattern-frequency-hz 10000 --quiet`

Result: PASS

- `rx_overflow = 0`
- `comp_overflow = 0`
- `usb_overflow = 0`
- `raw_path_avg_us = 83`
- `raw_direct_pack_avg_us = 68`
- PC observed throughput: about `11.17 MB/s`

## Conclusion

PARLIO partial callback alone sustains 10 MHz 16-channel capture: count-only mode received about 20 MB/s with zero overflow.

ISR memcpy into the existing internal raw ring also sustains 10 MHz: memcpy-only mode copied about 20 MB/s with zero overflow and no benchmark raw overflow.

The remaining 10 MHz full-stream failure therefore starts after ISR memcpy. The next bottleneck is most likely the normal pipeline after raw ring insertion: raw queue pressure, encode scheduling, comp queue pressure, cache sync cadence, and USB staging cadence.

## Recommended Next Patch

Do not spend time on PARLIO callback mechanics or ISR memcpy first. The next patch should reduce post-ISR per-block pressure, preferably by coalescing RAW frames before the comp/USB path or otherwise reducing queue/comp staging frequency without changing the proven no-gap PARLIO receive mode.
