# LA Dual EP IN Benchmark - 2026-06-15

Base commit: `9586743 la: benchmark single ep in throughput`

## Goal

Extend the LA EP IN benchmark from single EP85 to EP85+EP86 and measure whether
two bulk IN endpoints improve throughput for both internal DMA and already
cache-synced PSRAM sample blocks.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

`la-ep-in-bench` now supports:

```bash
--ep-count 1|2
```

For `--ep-count 2`:

- host submits async bulk reads to both LA EP85 and EP86;
- firmware tracks one in-flight transfer per endpoint;
- each endpoint resubmits on its own completion;
- status reports `ep_count` and `in_flight_mask`;
- normal LA streaming remains EP85-only and unchanged.

The benchmark still uses `65024B` endpoint transfer blocks.

## Test Commands

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench \
  --source internal --ep-count 2 --seconds 2 \
  --chunk-size 262144 --async-depth 8 \
  --buffer-bytes 4194304 --block-bytes 65024 --quiet

python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench \
  --source psram --ep-count 2 --seconds 2 \
  --chunk-size 262144 --async-depth 8 \
  --buffer-bytes 4194304 --block-bytes 65024 --quiet
```

## Results

| Source | EP count | Duration | Host rate | Host MiB/s | Per-EP completions | Device counters |
| --- | ---: | ---: | ---: | ---: | --- | --- |
| internal DMA | 1 | 1.5s | 36.37 MB/s | 34.71 MiB/s | EP85=209 | claim=0 xfer=0 stale=0 |
| internal DMA | 2 | 1.5s | 40.99 MB/s | 39.11 MiB/s | EP85=118 EP86=118 | claim=0 xfer=0 stale=0 |
| PSRAM direct, synced | 1 | 1.5s | 20.40 MB/s | 19.47 MiB/s | EP85=117 | claim=0 xfer=0 stale=0 |
| PSRAM direct, synced | 2 | 1.5s | 40.66 MB/s | 38.80 MiB/s | EP85=117 EP86=117 | claim=0 xfer=0 stale=0 |
| internal DMA | 2 | 2.0s | 40.96 MB/s | 39.10 MiB/s | EP85=157 EP86=157 | claim=0 xfer=0 stale=0 |
| PSRAM direct, synced | 2 | 2.0s | 40.64 MB/s | 38.80 MiB/s | EP85=155 EP86=155 | claim=0 xfer=0 stale=0 |

PSRAM direct dual-EP run:

- `bytes_completed=81345024`
- `submitted=1251`
- `completed=1251`
- `ep_count=2`
- `in_flight_mask=0`
- `sync_avg/max=16/296us`

## Regression

Build passed:

```bash
idf.py build
```

Flashed successfully on `/dev/cu.usbmodem11101`.

Normal 5MHz LA streaming warm retry passed:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- host throughput: `3.20 MiB in 0.300s`, `11.17 MB/s`

As in the previous run, the first cold 5MHz capture after benchmarks showed a
small startup-only `rx_overflow=6`; the immediate warm retry was clean.

## Conclusion

Two LA IN endpoints raise the practical throughput ceiling to about
`40.6-41.0 MB/s` on this host and firmware.

The surprising result is PSRAM direct mode:

- one EP PSRAM direct is only about `20.4 MB/s`;
- two EP PSRAM direct reaches about `40.6 MB/s`.

This suggests the single-EP PSRAM direct limit is not raw PSRAM cache-sync cost.
It is likely endpoint scheduling / DWC2 IN pipeline behavior when a single IN
endpoint repeatedly DMA-reads external memory. Using two IN endpoints keeps more
USB IN work available and fills the bus much better.

For high-rate LA streaming, a dual-IN design can plausibly fill USB HS practical
bandwidth even when data originates from cache-synced PSRAM blocks. The normal
LA protocol would still need framing/channel ownership rules for splitting a
stream across EP85/EP86 before this is production-safe.

## Next Step

Benchmark a production-like dual-EP path:

1. PSRAM sample block ring where every block has an explicit `SYNCED` state.
2. EP85 and EP86 independently pull only `SYNCED` blocks.
3. Completion returns blocks to `FREE`.
4. Optional internal DMA bounce variant for comparison.

That will answer whether the measured dual-EP ceiling can be used by the real LA
stream without corrupting frame order or ownership.
