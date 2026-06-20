# LA PRLE Stream Sequence Diagnostics - 2026-06-20

## Base

- Base commit: `65f421e la: add sequenced psram usb benchmark`
- Scope: diagnostics only.
- Hot path constraint: no BitScrambler, encoder, PRLE frame format, PSRAM writer, or USB aggregation policy change.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Firmware now reports PRLE block sequence visibility at three points:

- `prle_seq_ready_*`: block finalized and marked READY in PSRAM ring.
- `prle_seq_submit_*`: block selected and submitted to LA USB IN endpoint.
- `prle_seq_complete_*`: LA USB IN completion callback observed.

The status also reports the current inflight sequence low word for EP85/EP86.
The firmware counters intentionally use lightweight count/first/last/range checks only; with two IN endpoints, arrival/submission order is not guaranteed to be strictly monotonic, so exact sorted loss detection is done on the host.

Host PRLE stream parsing now records:

- received unique sequence count
- sorted sequence gaps
- duplicate sequence count
- resync bytes and bad headers
- pending reassembly bytes

`finalize_prle_stream_stats()` now drains already-buffered endpoint reassembly data before computing final stats, so a complete block left in the per-endpoint buffer is not reported as missing.

## Build

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `. /Users/franklong/esp/esp-idf/export.sh && idf.py build`: pass
- Flashed main HBProbe P4 via `/dev/cu.usbmodem11101`: pass

## Test Results

### 5MHz 16ch Product Path

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 1 --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
|---|---:|
| raw_overflow / encode_overflow / psram_overflow | 0 / 0 / 0 |
| PRLE frames | 310 |
| ready sequence | 310, 0..309, missing 0 |
| submit sequence | 310, 0..309, missing 0 |
| complete sequence | 310, 0..309, missing 0 |
| host blocks / unique seqs | 310 / 310 |
| host sorted_sequence_errors / missing_sequences | 0 / 0 |
| host bad_headers / resync_bytes | 0 / 0 |

The normal product capture path still passes.

### 40MHz, 7 Physical Channels, Async Host, Short Capture

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 0.2 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --async-depth 8 --timeout-ms 20000 --quiet
```

Representative final run:

| Field | Value |
|---|---:|
| raw_overflow / encode_overflow / psram_overflow | 0 / 0 / 0 |
| PSRAM ring wraps | 1 |
| PRLE frames | 496 |
| ready sequence | 496, 0..495, missing 0 |
| submit sequence | 496, 0..495, missing 0 |
| complete sequence | 496, 0..495, missing 0 |
| host blocks / unique seqs | 496 / 496 |
| host sorted_sequence_errors / missing_sequences | 0 / 0 |
| host bad_headers / resync_bytes / pending | 7 / 4695 / 3 bytes |

Short async capture is sequence-complete after host reassembly drain. The remaining small `bad_headers/resync_bytes` means the host parser still sees non-header bytes at boundaries, but no block sequence is lost in this run.

### 40MHz, 7 Physical Channels, Async Host, 1s Capture

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 1 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --async-depth 8 --timeout-ms 20000 --quiet
```

Result:

| Field | Value |
|---|---:|
| raw_overflow / encode_overflow / psram_overflow | 0 / 0 / 0 |
| PSRAM ring wraps | 5 |
| PRLE frames | 2480 |
| ready sequence | 2480, 0..2479, missing 0 |
| submit sequence | 2480, 0..2479, missing 0 |
| complete sequence | 2480, 0..2479, missing 0 |
| host blocks / unique seqs | 2414 / 2414 |
| host sorted_sequence_errors / missing_sequences | 58 / 66 |
| host bad_headers / resync_bytes / pending | 175 / 395319 / 18 bytes |

The firmware side is complete through USB submit and DCD completion. The loss is visible only after host async reception/parsing.

## Interpretation

1. The P4 PRLE product front-end and encoder did not overflow in these tests.
2. Firmware READY, USB submit, and USB complete counters are internally consistent.
3. Synchronous host read path is clean for 5MHz and previously clean for 40MHz short bounded runs.
4. The Python async read path can lose or mis-parse PRLE blocks during longer runs, especially when the 65024B PSRAM block ring wraps multiple times.
5. `sequence_errors` in host output is arrival-order only and is not a loss signal with two endpoints. Use `sorted_sequence_errors`, `missing_sequences`, `duplicates`, `bad_headers`, and `resync_bytes`.

## Remaining Hypothesis

The current GUI/async symptom is most likely in host async reception/reassembly or at the PRLE block stream boundary, not in PARLIO, BitScrambler, encoder, or firmware USB completion.

The suspicious signs are:

- firmware reports all sequences completed;
- host async reports `bad_headers` and large `resync_bytes`;
- short run can be complete, long run with multiple PSRAM block ring wraps loses host-visible sequences.

## Next Patch

1. Add host raw transfer dump around the first bad PRLE header, including endpoint, transfer index, actual length, first 64 bytes, nearest magic offset, and expected sequence.
2. Split host async into strict producer/consumer queues: libusb callback only copies completed transfer bytes into a bounded queue; parser runs on a separate thread and owns reassembly.
3. Add optional PRLE block header CRC/header checksum so host can distinguish bad parser alignment from corrupted USB payload.
4. For product mode, consider stopping bounded capture before PRLE PSRAM block ring wraps when host live streaming is enabled and host cannot keep up, then continue uploading saved blocks after capture stops.

