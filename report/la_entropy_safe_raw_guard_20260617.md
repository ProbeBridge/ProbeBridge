# LA Entropy Safe Raw Guard - 2026-06-17

## Base

- Base commit: `bead070 report: confirm prle pair product path`
- Scope: host-side entropy/raw-buffer safety update. No firmware code was changed.

## Goal

Finish the Task2 entropy product path so high-entropy captures do not export a direct-DMA raw-buffer window after it may have been overwritten by stop-late DMA writes.

## Files Changed

- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

### Raw-buffer defaults

The default direct raw-buffer payload is now:

```text
LA_RAW_DIRECT_DEFAULT_PAYLOAD_BYTES = 4 MiB
```

8 MiB direct payload is not used as the default because Task0 found a case where `parlio_rx_unit_receive()` returned success but no partial callbacks arrived with an 8 MiB payload / 2049 estimated descriptors.

### High-entropy stop guard

Added:

```text
LA_RAW_DIRECT_STOP_GUARD_BYTES = 3 MiB
--raw-stop-guard-bytes
```

`la-capture-auto` high-entropy mode now computes:

```text
safe_target = align64(payload_bytes - max(raw_stop_guard_bytes, rx_bytes, 64))
```

If the requested target exceeds this safe target, the host clamps it and prints:

```text
psram_full_overflow=1
requested_target_bytes=<original>
target_bytes=<safe target>
payload_bytes=<payload>
stop_guard_bytes=<guard>
```

If the payload is too small to leave the guard, the command fails before starting the raw-buffer capture.

This complements the Task0 `readback_safe` rule in `la-capture-raw-buffer`, which refuses `.raw` / `.sr` readback if:

- no callback data was observed;
- the total DMA bytes observed by callbacks exceed the payload capacity;
- the direct segment/buffer table overflowed.

## Tests

### Syntax

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: PASS.

### High-Entropy Auto Path

Setup:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind counter12 --base-hz 20000000 --quiet

python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.02 \
  --target-bytes 1048576 \
  --rx-bytes 32768 \
  --entropy-probe-bytes 262144 \
  --entropy-threshold-x1000 999999999 \
  --read-window first --read-all \
  --output capture/la_entropy_task2_20260617/high_entropy_raw_retry.bin \
  --sr-output capture/la_entropy_task2_20260617/high_entropy_raw_retry.sr \
  --quiet
```

The first attempt before reboot failed at PRLE probe start with `USB Pipe error`, consistent with the known high-rate benchmark state/heap issue. After recovery through the macOS P4 workflow, the retry passed.

Result:

- entropy decision: `high_entropy=1`, reason `mixed-raw-frame`
- selected mode: `direct-psram-raw-buffer`
- requested target: `1048576`
- target after guard: `1048576`
- payload: `4194304`
- stop guard: `3145728`
- `psram_full_overflow=0`
- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `partial_bytes_total=1052604`
- `late_callbacks=0`
- `readback_safe=1`
- callback-window rate: about `76.97 MB/s`
- `.sr` output written successfully

### High-Entropy Safe-Depth Clamp

Setup:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.03 \
  --target-bytes 2097152 \
  --rx-bytes 32768 \
  --entropy-probe-bytes 262144 \
  --entropy-threshold-x1000 999999999 \
  --quiet
```

Result:

- entropy decision: `high_entropy=1`, reason `mixed-raw-frame`
- selected mode: `direct-psram-raw-buffer`
- requested target: `2097152`
- clamped target: `1048576`
- payload: `4194304`
- stop guard: `3145728`
- `psram_full_overflow=1`
- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `partial_bytes_total=1051584`
- `late_callbacks=0`
- `readback_safe=1`
- callback-window rate: about `78.98 MB/s`

This is the intended product behavior when high-entropy data exceeds safe bounded capture depth: stop early, report the overflow condition, and keep the captured window valid.

### Low-Entropy Auto Path

Setup:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind pwm --base-hz 20000000 --quiet

python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.03 \
  --target-bytes 524288 \
  --entropy-probe-bytes 262144 \
  --psram-buffer-bytes 1048576 \
  --stream-drain-seconds 0.5 \
  --quiet
```

Result:

- entropy decision: `high_entropy=0`, reason `rle-useful`
- selected mode: `pair-u64-prle-usb-stream`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_overwrite_risk_count=0`
- `rle_frame_count=16`
- `raw_frame_count=0`
- USB stream submit/complete: `1/1`
- host bad headers / sequence errors: `0 / 0`

### Normal 5MHz Streaming Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 --seconds 0.5 --timeout-ms 10000 --quiet
```

Result:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- raw ring high watermark: `3/8`
- comp ring high watermark: `29/32`
- PC throughput: about `11.28 MB/s`

## Conclusion

Task2 is now complete for the current product path:

- low entropy: pair-u64 PRLE to PSRAM blocks and USB stream;
- high entropy: bounded direct-PSRAM raw buffer;
- over-depth high entropy: clamp to a safe target and print `psram_full_overflow=1`;
- unsafe or empty direct raw-buffer readback: refused by the host.

Remaining follow-up:

- Firmware should eventually reduce raw direct stop latency and expose a measured guard recommendation.
- 8 MiB direct-PSRAM payload no-callback behavior needs a separate PARLIO/GDMA descriptor investigation.
- Task3 still needs 12-bit counter continuity validation.
