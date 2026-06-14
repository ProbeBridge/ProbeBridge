# LA Capture Raw Buffer Mode - 2026-06-14

## Base

- Base commit: `905cff4 la: add gpio coarse trigger benchmark`
- Goal: prevent accidental 40MHz x 16ch use of the normal streaming pipeline, and expose an explicit direct-PSRAM raw-buffer capture command for bounded high-rate capture.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`

## User-Facing Streaming Guard

Normal `la-capture` now estimates 16-channel raw payload as:

```text
estimated_raw_bytes_per_sec = sample_rate_hz * 2
```

The default guard is:

```text
LA_STREAM_SAFE_BYTES_PER_SEC = 20 * 1024 * 1024
```

If the estimated raw rate is above this threshold, `la-capture` exits before starting firmware capture unless `--force-streaming` is supplied. For 40MHz x 16ch:

```text
estimated raw payload = 80,000,000 B/s
guard = 20,971,520 B/s
```

The error text recommends:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer --sample-rate 40000000 --payload-bytes 8388608 --target-bytes 8323072 --rx-bytes 32768 --quiet
```

This avoids the previous behavior where users could accidentally run the unsupported normal streaming path and only see raw/comp overflow after timeout.

`--force-streaming` remains available for diagnostics.

## Raw-Buffer Command Behavior

New command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 40000000 \
  --payload-bytes 8388608 \
  --target-bytes 8323072 \
  --rx-bytes 32768 \
  --trigger none \
  --quiet
```

Behavior:

- Uses the existing direct raw-memory benchmark path with `direct-psram-dma`.
- Uses `indirect_mount=false`.
- Uses an app-owned PSRAM payload.
- Does not run encode, RLE, RAW pack, or normal LA USB streaming during capture.
- Stops by target bytes, or by the existing coarse GPIO trigger/post-trigger path if `--trigger gpio` is selected.
- Prints raw-buffer rates separately for theoretical, callback-window, and start-to-done timing.
- Retains the captured payload after stop for optional raw readback.
- Releases any previous retained raw payload before starting a new raw-buffer capture.

Firmware support added:

- `HBPROBE_REQ_LA_RAW_MEM_RELEASE = 0x51`
- Host calls this before a new raw-buffer capture to free the previous retained direct payload.

Optional raw readback is present as a raw byte window only:

```bash
--read-window first|last --read-bytes N --output raw.bin
```

No decoder or sample-continuity validator is implemented in this patch.

## Status Summary Fields

`la-capture-raw-buffer` prints:

- `sample_rate_hz`
- `theoretical` in B/s, MB/s, MiB/s
- `callback_window` in B/s, MB/s, MiB/s
- `start_to_done` in B/s, MB/s, MiB/s
- `payload_bytes`
- `target_bytes`
- `target_le_payload`
- `rx_overflow`
- `edata_out_of_range`
- `descriptor_wrap_count`
- `setup_stage`
- `setup_error`
- `capture_done`
- `validity`
- `direct_mode`
- `indirect_mount`
- `observed`
- `checksum`

## Test Results

Build:

```text
idf.py build: PASS
idf.py -p /dev/cu.usbmodem11101 flash: PASS
```

### A. Normal Streaming Guard

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 40000000 --seconds 0.1 --quiet
```

Result:

```text
Rejected before LA start: PASS
estimated raw payload: 80,000,000 B/s
recommended command: la-capture-raw-buffer
```

### B. Forced Streaming Diagnostic

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 40000000 --seconds 0.1 --force-streaming --timeout-ms 10000 --quiet
```

Result:

```text
Exit: expected failure
Message: "Streaming encode/queue path did not keep up. Front-end may still be OK."
rx_overflow: 258
comp_overflow: 20456
usb_overflow: 0
raw_ring_high_watermark: 8
comp_ring_high_watermark: 32
partial_bytes_per_sec: 71851981
raw_direct_pack_avg/max: 146/531 us
```

This confirms the 40MHz failure is the normal streaming encode/queue path, not USB overflow.

### C. 40MHz Direct Raw-Buffer Capture

| Payload | Target | Done | rx_overflow | edata OOR | descriptor_wrap | Callback window B/s | MB/s | MiB/s | Observed bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 MiB | 4,128,768 | 1 | 0 | 0 | 1 | 78,924,187 | 78.924 | 75.268 | 4,132,793 |
| 8 MiB | 8,323,072 | 1 | 0 | 0 | 1 | 79,456,467 | 79.456 | 75.776 | 8,327,097 |

Both runs used:

```text
sample_rate_hz: 40,000,000
theoretical: 80,000,000 B/s
rx_bytes: 32,768
setup_stage: 11
setup_error: 0
indirect_mount: 0
```

The active callback-window rate is near the theoretical 80,000,000 B/s. Start-to-done rate is much lower because it includes setup/stop/control overhead and should not be used as the active receive bandwidth.

The host summary conservatively reports `validity='circular overwritten view'` when `descriptor_wrap_count > 0`, even when `target_bytes <= payload_bytes`. This needs sample-continuity validation before claiming a valid bounded burst window.

### D. Normal 5MHz Streaming Regression

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 1 --timeout-ms 10000 --quiet
```

Result:

```text
Exit: overflow diagnostic
rx_overflow: 6
comp_overflow: 0
usb_overflow: 0
raw_ring_high_watermark: 8
comp_ring_high_watermark: 27
partial_bytes_per_sec: 9424966
raw_direct_pack_avg/max: 67/306 us
```

This was recorded as an intermittent normal streaming queue-pressure run. The patch does not intentionally change the normal streaming pipeline, and this task does not optimize that path.

## Capture Mode Distinctions

Streaming capture:

- Runs PARLIO -> raw ring -> RAW/RLE encode -> comp queue -> USB LA endpoint.
- Uses existing LA frame protocol.
- Suitable for currently tested lower-rate continuous streaming.
- Rejected by default above the safe software streaming threshold.

Direct raw-buffer capture:

- Runs PARLIO + BitScrambler directly into an app-owned PSRAM payload.
- No encode, RLE, RAW pack, comp queue, or normal USB streaming during capture.
- Suitable for bounded high-rate raw capture feasibility.
- Host reads status immediately; raw payload readback is optional raw bytes only.

Circular overwritten view:

- The app-owned DMA payload is a descriptor-ring view.
- If DMA wraps before stop or if the wrap counter is non-zero, the retained payload may not be a simple linear first-sample-to-last-sample buffer.
- Current tool reports this conservatively.

Valid bounded burst:

- Requires `target_bytes <= payload_bytes`.
- Requires no unexpected wrap before stop.
- Still needs sample-continuity validation before product-level claims.

## Remaining Work

- Add sample-continuity validation for direct raw-buffer payloads.
- Add raw payload readback decoder for BitScrambler group-major data.
- Refine descriptor wrap accounting to distinguish normal ring terminal wrap from payload overwrite.
- Integrate coarse GPIO trigger with raw-buffer command into a more complete trigger workflow.
- Later: sample-accurate trigger by scanning/decoding captured payload or by FPGA/front-end trigger assist.
