# LA raw memory autostop 40MHz benchmark

Date: 2026-06-14
Base commit: 7866e2e (`la: add raw memory capture benchmark`)

## Scope

This patch improves only the raw-memory benchmark path. It does not change normal LA streaming, RLE/RAW/AUTO policy, RAW pack kernels, USB aggregation, BitScrambler program, host LA frame protocol, or the production PARLIO no-gap mode.

Production PARLIO mode remains:

- `on_partial_receive`
- `partial_rx_en = true`
- `indirect_mount = true`

## Files changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Auto-stop state machine

New host command support:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode copy-psram \
  --sample-rate 40000000 \
  --target-bytes <N> \
  --buffer-bytes <N> \
  --auto-stop
```

Firmware behavior:

1. Host sets PSRAM buffer size with `HBPROBE_REQ_LA_RAW_MEM_SET_BUFFER`.
2. Host sets target bytes and auto-stop flag with `HBPROBE_REQ_LA_RAW_MEM_SET_TARGET`.
3. ISR copies partial PARLIO data into PSRAM until target bytes or buffer full.
4. ISR sets a stop-request flag and reason, then notifies a temporary stop task.
5. Stop task calls `hbprobe_la_stop()`, computes checksum, frees the PSRAM buffer, and marks capture done.
6. Host polls `raw_mem_capture_done`; it no longer sends a time-critical stop command while capture is running.

The stop task is created only for raw-memory auto-stop capture and deletes itself after completion, so it is not a normal LA streaming resident task.

Auto-stop reasons:

- `1`: target bytes reached
- `2`: buffer full

## Status fields added

- `raw_mem_target_bytes`
- `raw_mem_auto_stop`
- `raw_mem_auto_stop_reason`
- `raw_mem_late_callbacks_after_full`
- `raw_mem_stop_requested_from_isr`
- `raw_mem_stop_completed_by_task`
- `raw_mem_capture_done`
- `raw_mem_capture_duration_us`
- `raw_mem_effective_bytes_per_sec`

## Build

Command:

```bash
idf.py build
```

Result: pass.

Firmware size:

- `hbprobe.bin`: `0xb1dd0`
- app partition free: `0x4e230` bytes, 31%

Additional checks:

- `git diff --check`: pass
- `python -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass

## Test table

All tests below used `RAW_MEM_COPY_TO_PSRAM`, `--auto-stop`, and equal `target-bytes` / `buffer-bytes`.

| Rate | Target | Captured | Duration us | Effective B/s | rx_overflow | buffer_overflow | late callbacks | callback avg/max | Result |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 20MHz | 4MB | 4,194,304 | 109,122 | 38,436,832 | 0 | 0 | 0 | 27/50us | pass |
| 40MHz | 1MB | 1,048,576 | 21,151 | 49,575,717 | 0 | 0 | 0 | 27/54us | pass |
| 40MHz | 2MB | 2,097,152 | 42,857 | 48,933,709 | 0 | 0 | 0 | 28/58us | pass |
| 40MHz | 4MB | 4,194,304 | 82,816 | 50,646,058 | 0 | 0 | 0 | 28/50us | pass |
| 40MHz | 8MB | 8,388,608 | 146,456 | 57,277,325 | 0 | 0 | 0 | 24/53us | pass |

Each 40MHz run reached `raw_mem_auto_stop_reason = 1`, `raw_mem_stop_requested_from_isr = 1`, `raw_mem_stop_completed_by_task = 1`, and `raw_mem_capture_done = 1`.

## Interpretation

The previous 40MHz copy-to-PSRAM failure was partly USB control starvation: when the host had to send a stop request while high-rate ISR copy was running, the control transfer could time out or observe reset-like behavior.

Auto-stop removes that host stop dependency and proves the benchmark can complete bounded captures at 40MHz targets up to 8MB without `rx_overflow` or PSRAM buffer overflow.

However, the copy path is still not an 80MB/s memory-capture path. At 40MHz x 16ch, expected raw data rate is 80MB/s. The measured effective copy rate is about 50-57MB/s. This means the ISR software copy path is the current limit. The benchmark completes because it stops at target bytes, but the device-side measured duration is longer than a true 80MB/s capture should require.

## Partial block size investigation

Current app config:

- `parlio_rx_unit_config_t.max_recv_size = HBPROBE_LA_RAW_BLOCK_SIZE = 4096`
- `parlio_rx_unit_receive(..., HBPROBE_LA_RAW_BLOCK_SIZE, ...)`
- `partial_rx_en = true`
- `indirect_mount = true`

ESP-IDF PARLIO RX driver behavior:

- `on_partial_receive` is called from the GDMA descriptor-done callback.
- `edata->data` is the just-finished DMA node buffer.
- `edata->recv_bytes` is `gdma_link_get_length(... curr_node_id)`.
- With `indirect_mount=true`, after the callback the driver also copies that DMA node into the user receive buffer.

The approximate 2048-byte callback size is explained by the driver DMA node split. For infinite transactions it requires at least two DMA nodes, and the mount logic splits a 4096-byte body into two aligned nodes. Therefore callbacks are around 2048 bytes. This is controlled by the PARLIO driver's DMA node mounting around `max_recv_size` / receive payload size and alignment, not by the BitScrambler program.

4096/8192-byte partial callbacks may be possible by increasing the receive payload/max receive size, for example to 8192 or 16384 bytes, because the driver would still split into at least two larger nodes. That should be tested separately because it changes callback cadence and DMA node ownership, even if `partial_rx_en` and `indirect_mount` remain unchanged.

## Normal 5MHz streaming regression

Command:

```bash
hbprobe_bulk.py la-capture-pattern --sample-rate-hz 5000000 --seconds 1 \
  --pattern-mode alt-5a --pattern-frequency-hz 10000 --quiet
```

Clean run:

- `rx_overflow = 0`
- `comp_overflow = 0`
- `usb_overflow = 0`
- `raw_ring_high_watermark = 4`
- `comp_ring_high_watermark = 11`
- `raw_path_avg_us = 84`
- `raw_direct_pack_avg_us = 68`
- PC observed throughput: 11.17MB/s

## Conclusion

Bounded auto-stop answers the immediate question:

- 40MHz copy-to-PSRAM did fail partly because USB control/stop was starved.
- After removing host stop timing, bounded captures complete up to 8MB.
- The ISR PSRAM copy path still does not sustain the theoretical 80MB/s stream rate; measured effective throughput is about 50-57MB/s at 40MHz.

This supports a claim of bounded 40MHz raw-memory benchmark completion, not a claim of true sustained 40MHz x 16ch software-copy capture.

## Next recommendation

1. Test larger PARLIO partial nodes by increasing receive/max size to 8192 or 16384 in a benchmark-only mode.
2. Investigate `indirect_mount=false` / app-owned DMA buffer ownership for true zero-copy or one-copy capture.
3. If direct PSRAM DMA is supported safely, add a separate `direct-psram-dma` benchmark; otherwise consider an IDF driver modification or a dedicated DMA buffer rotation path.

