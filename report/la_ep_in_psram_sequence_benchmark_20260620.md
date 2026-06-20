# LA EP IN PSRAM Sequence Benchmark - 2026-06-20

## Scope

Goal: directly test PSRAM-to-USB LA EP IN integrity before considering an internal DMA bounce buffer.

This task only changed the `la-ep-in-bench` diagnostic path and host-side benchmark validator. It did not modify the BitScrambler, PRLE encoder, PSRAM writer, normal LA frame protocol, compression policy, or product sampling hot path.

Base commit before this task:

```text
5060c28 la: validate psram usb stream parsing
```

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Firmware benchmark blocks now carry a 32-byte little-endian sequence header for PSRAM sources:

```text
0x00 u32 magic        0x42495045 ("EPIB")
0x04 u16 version      1
0x06 u16 header_bytes 32
0x08 u64 sequence
0x10 u32 block_index
0x14 u32 block_bytes
0x18 u32 payload_bytes
0x1c u32 source_mode
```

For direct PSRAM source, the sequence header is written immediately before endpoint submission and the header cache line is cleaned.

For PSRAM-ring source, the sequence header is written in the ring sync task before the full block cache clean and before the block is marked READY. USB submission then only consumes already-synced READY blocks.

Host tool `hbprobe_bulk.py la-ep-in-bench` gained:

```text
--validate-sequence
```

The validator reassembles fixed-size benchmark blocks per endpoint, validates headers, tracks duplicates/missing sequence numbers, and resynchronizes on `EPIB` magic if a run starts with stale or partial endpoint data.

## Build And Flash

Build:

```text
. /Users/franklong/esp/esp-idf/export.sh && idf.py build
```

Result: pass.

Firmware was flashed to `/dev/cu.usbmodem11101` after the final build.

## Test Results

### 2 EP Internal Baseline

Command:

```text
python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench --source internal --ep-count 2 --seconds 3 --block-bytes 65024 --async-depth 1 --timeout-ms 10000 --quiet
```

Result:

```text
host rate: 39.06 MB/s
device completed bytes: 117303296
claim_fail: 0
xfer_fail: 0
stale: 0
last_error: 0
```

### 2 EP Direct PSRAM, 30MB Buffer

Command:

```text
python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench --source psram --ep-count 2 --seconds 3 --block-bytes 65024 --buffer-bytes 31457280 --async-depth 1 --timeout-ms 10000 --validate-sequence --quiet
```

Result:

```text
host rate: 38.38 MB/s
device rate: 38.30 MB/s
blocks: 1772
missing: 0
sorted_errors: 0
duplicates: 0
bad_headers: 0
invalid_headers: 0
```

### 2 EP PSRAM Ring, 30MB Buffer

Command:

```text
python3 code/hbprobe/tools/hbprobe_bulk.py la-ep-in-bench --source psram-ring --ep-count 2 --seconds 10 --block-bytes 65024 --buffer-bytes 31457280 --async-depth 1 --timeout-ms 10000 --validate-sequence --quiet
```

Result:

```text
host rate: 38.03 MB/s
device rate: 38.00 MB/s
blocks: 5852
missing: 0
sorted_errors: 0
duplicates: 0
bad_headers: 0
invalid_headers: 0
ring_wrap: 19
ring_resync: 6335
```

After final flash, a 1-second smoke test also passed:

```text
host rate: 38.62 MB/s
blocks: 596
missing: 0
sorted_errors: 0
duplicates: 0
bad_headers: 0
invalid_headers: 0
```

## 5MHz Normal LA Regression

Command:

```text
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 1 --timeout-ms 10000 --quiet
```

Result:

```text
raw_overflow: 0
encode_overflow: 0
psram_overflow: 0
usb_stream_submit_count: 310
usb_stream_complete_count: 310
usb_stream_claim_fail_count: 0
usb_stream_xfer_fail_count: 0
usb_stream_stale_complete_count: 0
payload_complete: 310
payload_short: 0
bad_headers: 0
sorted_sequence_errors: 0
```

The normal product capture path was not changed.

## Interpretation

The direct PSRAM and PSRAM-ring benchmark paths can stream through two LA IN endpoints at about 38 MB/s with no sequence loss or corrupted benchmark headers.

This argues against a generic "PSRAM buffer passed to USB DMA is corrupting data" problem. An internal DMA bounce buffer is not justified as the next default fix for the product path.

The earlier PRLE live async gaps are more likely in PRLE block lifecycle, PRLE host reassembly, stop/drain behavior, or endpoint stale-data handling rather than the basic PSRAM-to-USB path.

The sequence validator needed magic-based resynchronization because endpoint reads can begin with stale or partial data from a previous benchmark run. Without resync, one initial offset makes every following fixed-block parse look like a bad header.

## Next Recommendation

Next diagnostic should stay on the product PRLE stream path:

1. Add/verify PRLE block sequence accounting at the point blocks become USB READY.
2. Compare firmware submitted/completed PRLE sequence set with host received sequence set.
3. Fix PRLE start/stop endpoint drain so a new capture cannot begin with stale partial endpoint data.
4. Keep direct PSRAM USB bounce as an A/B option only if PRLE-specific sequence accounting still points to USB DMA visibility.

