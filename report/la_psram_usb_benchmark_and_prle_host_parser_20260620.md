# LA PSRAM USB Benchmark and PRLE Host Parser Check - 2026-06-20

## Scope

This task did not modify the BitScrambler -> encoder -> PSRAM hot path.

Changed areas:

- `code/hbprobe/main/hbprobe_la.c`
  - Added benchmark-only recovery for stale `la-ep-in-bench` USB IN in-flight state.
  - The recovery reopens LA IN endpoints only when the EP benchmark is inactive but still marked in-flight.
  - Added the same recovery to LA session start preparation so EP benchmark residue cannot block later PRLE/LA starts.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Fixed PRLE stream host parsing to reassemble variable-length PRLE blocks from per-EP byte streams.
  - Added payload length/header counters.
  - Disabled the invalid dual-EP assumption that the first completed block must be sequence 0.
  - Delayed async reader start for `--stream-after-stop`; the after-stop path still needs further firmware/script work because no PRLE stream blocks were submitted in the tested run.

## Why PSRAM USB Benchmark First

Direct PSRAM -> USB EP IN benchmark is the cleaner first check because it isolates USB/DWC2/TinyUSB readout from PRLE encode and PSRAM writer behavior.

The earlier proposed internal DMA bounce is useful as an A/B diagnostic, but it is not the first test because it adds another copy and changes the live stream path. The direct benchmark can answer whether PSRAM-backed USB IN can sustain the required bandwidth before changing PRLE stream ownership.

## Build And Flash

- ESP-IDF: `/Users/franklong/esp/esp-idf`, reported as ESP-IDF 6.2.
- Build command: `. /Users/franklong/esp/esp-idf/export.sh && idf.py build`
- Flash command: `. /Users/franklong/esp/esp-idf/export.sh && idf.py -p /dev/cu.usbmodem11101 flash`
- Result: build and flash passed.

## PSRAM USB EP Benchmark

Command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench \
  --source <internal|psram|psram-ring> \
  --ep-count 2 \
  --seconds 3 \
  --block-bytes 65024 \
  --buffer-bytes 31457280 \
  --async-depth 1 \
  --timeout-ms 10000 \
  --quiet
```

Results:

| Source | Host throughput | Device completed | Host errors | Device xfer/stale | Notes |
|---|---:|---:|---:|---:|---|
| internal | 39.98 MB/s | 120,034,304 B | none | xfer=0, stale=0 | Baseline, two EPs |
| psram | 39.29 MB/s | 117,823,488 B | none | xfer=0, stale=2 | Direct PSRAM source |
| psram-ring | 39.15 MB/s | 117,303,296 B | none | xfer=0, stale=2 | PSRAM blocks + async cache sync |

The benchmark also exposed an old benchmark control issue: after a run, the device may still have LA EP transfers marked in-flight. The new recovery prevents this stale benchmark state from blocking the next benchmark or PRLE start.

Limitation: current `la-ep-in-bench` payload has no per-block sequence header. It proves throughput/control behavior, but cannot by itself prove PRLE logical block continuity.

## PRLE Host Parser Fix

Previous host code treated each USB read as one PRLE block. That is wrong for USB bulk: host reads are byte stream chunks, and PRLE blocks have variable logical length:

```text
logical_len = header_bytes + payload_bytes
```

The host now keeps one reassembly buffer per endpoint and cuts blocks by the PRLE header's logical length.

The fix removed false `payload_short` reports:

| Test | Before | After |
|---|---:|---:|
| 40MHz/7ch async 2EP `payload_short` | 62 | 0 |
| 40MHz/7ch async 2EP firmware overflow | 0 | 0 |

Remaining issue after parser fix:

- 40MHz/7ch async 2EP live stream still showed `sorted_sequence_errors=45`, `bad_headers=153`.
- 40MHz/7ch async 1EP live stream still showed `sorted_sequence_errors=22`, `bad_headers=63`.
- Non-async 40MHz/7ch stream parsed cleanly (`sorted_sequence_errors=0`, `bad_headers=0`) but host readout was too slow, so capture stopped via bounded PSRAM full-stop.
- 5MHz product path regression was clean:
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
  - `usb_stream_xfer_fail_count=0`
  - host `payload_complete=310`, `payload_short=0`, `bad_headers=0`, `sorted_sequence_errors=0`

## Interpretation

The direct PSRAM USB throughput path can sustain about 39 MB/s over two LA IN endpoints in this setup. This is well above the 40MHz/7ch PRLE compressed live stream rate, which is about 12 MB/s.

The original `payload_short` symptom was host parser error, not proof of firmware short transfer.

The remaining async PRLE sequence/header errors are not explained by encoder overflow or PSRAM overflow:

- firmware `raw_overflow=0`
- firmware `encode_overflow=0`
- firmware `psram_overflow=0`
- firmware `usb_stream_submit_count == usb_stream_complete_count`
- firmware `usb_stream_xfer_fail_count=0`
- firmware `usb_stream_stale_complete_count=0`

The next most likely causes are:

1. Direct PSRAM -> USB DMA visibility/lifetime issue under live async pressure.
2. Host async reader/libusb behavior still mishandling a byte stream edge case.
3. PRLE live stream block reuse/lifecycle issue that is not exposed by current counters.

## Next Step

Do not touch BitScrambler/encoder/PSRAM writer first.

Recommended next diagnostic:

1. Add sequence headers to `la-ep-in-bench` PSRAM/PSRAM-ring blocks.
2. Validate PSRAM -> USB direct async readout with the same parser model and two EPs.
3. If sequence loss appears in that benchmark, test a small internal DMA bounce path as an A/B USB DMA visibility check.
4. If the sequence benchmark is clean, focus on PRLE live stream block lifecycle/status counters.

