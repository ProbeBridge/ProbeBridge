# LA Direct PSRAM DMA Rate Accounting - 2026-06-14

## Base

- Base commit: `85a10dd`
- Scope: diagnostics only for raw-memory benchmark rate accounting.
- Normal LA streaming, compression policy, RAW pack kernels, USB aggregation, BitScrambler program, and host LA frame protocol were not optimized or redesigned in this patch.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Added Diagnostics

The LA status structure now appends these raw-memory timing/rate fields:

- `raw_mem_start_call_us`
- `raw_mem_first_callback_us`
- `raw_mem_last_callback_us`
- `raw_mem_stop_request_us`
- `raw_mem_stop_done_us`
- `raw_mem_bytes_at_first_callback`
- `raw_mem_bytes_at_last_callback`
- `raw_mem_theoretical_bytes_per_sec`
- `raw_mem_callback_window_bytes_per_sec`
- `raw_mem_start_to_stop_request_bytes_per_sec`
- `raw_mem_start_to_done_bytes_per_sec`

Host output now prints each rate as:

- raw B/s
- decimal MB/s, using B/s / 1,000,000
- binary MiB/s, using B/s / 1,048,576

Callback-window rate is computed from:

```text
bytes = raw_mem_bytes_at_last_callback - raw_mem_bytes_at_first_callback
time  = raw_mem_last_callback_us - raw_mem_first_callback_us
```

This excludes the first completed callback block and includes the last callback block. It intentionally excludes setup/start time and stop-task cleanup time.

## Build And Flash

- `idf.py build`: pass
- `idf.py -p /dev/cu.usbmodem11101 flash`: pass
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass

## Test Results

### 40MHz Direct PSRAM DMA, 4MB Payload/Target

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-bench-raw-mem \
  --mode direct-psram-dma \
  --sample-rate 40000000 \
  --target-bytes 4194304 \
  --buffer-bytes 4194304 \
  --rx-bytes 32768 \
  --auto-stop \
  --seconds 2 \
  --timeout-ms 15000 \
  --quiet
```

| Metric | Result |
|---|---:|
| configured sample rate | 40,000,000 Hz |
| theoretical raw rate | 80,000,000 B/s = 80.000 MB/s = 76.294 MiB/s |
| callback-window rate | 78,930,672 B/s = 78.931 MB/s = 75.274 MiB/s |
| start-to-stop-request rate | 39,017,564 B/s = 39.018 MB/s = 37.210 MiB/s |
| start-to-done rate | 19,715,926 B/s = 19.716 MB/s = 18.803 MiB/s |
| bytes captured/observed | 4,198,329 |
| rx_overflow | 0 |
| edata out of range | 0 |
| descriptor wraps | 1 |
| partial block min/avg/max | 505 / 3641 / 4032 bytes |
| callback avg/max | 1 / 4 us |

### 40MHz Direct PSRAM DMA, 8MB Payload/Target

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-bench-raw-mem \
  --mode direct-psram-dma \
  --sample-rate 40000000 \
  --target-bytes 8388608 \
  --buffer-bytes 8388608 \
  --rx-bytes 32768 \
  --auto-stop \
  --seconds 2 \
  --timeout-ms 15000 \
  --quiet
```

| Metric | Result |
|---|---:|
| configured sample rate | 40,000,000 Hz |
| theoretical raw rate | 80,000,000 B/s = 80.000 MB/s = 76.294 MiB/s |
| callback-window rate | 79,538,438 B/s = 79.538 MB/s = 75.854 MiB/s |
| start-to-stop-request rate | 39,672,851 B/s = 39.673 MB/s = 37.835 MiB/s |
| start-to-done rate | 19,955,519 B/s = 19.956 MB/s = 19.031 MiB/s |
| bytes captured/observed | 8,392,633 |
| rx_overflow | 0 |
| edata out of range | 0 |
| descriptor wraps | 1 |
| partial block min/avg/max | 505 / 3641 / 4032 bytes |
| callback avg/max | 1 / 4 us |

### 40MHz Count-Only Reference

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-bench-raw-mem \
  --mode count \
  --sample-rate 40000000 \
  --target-bytes 8388608 \
  --rx-bytes 32768 \
  --auto-stop \
  --seconds 2 \
  --timeout-ms 15000 \
  --quiet
```

| Metric | Result |
|---|---:|
| configured sample rate | 40,000,000 Hz |
| theoretical raw rate | 80,000,000 B/s = 80.000 MB/s = 76.294 MiB/s |
| callback-window rate | 79,973,641 B/s = 79.974 MB/s = 76.269 MiB/s |
| start-to-done rate | 79,847,458 B/s = 79.847 MB/s = 76.148 MiB/s |
| bytes counted | 160,907,001 |
| rx_overflow | 0 |
| edata out of range | 0 |
| descriptor wraps | 0 |
| partial block min/avg/max | 2240 / 3640 / 4032 bytes |
| callback avg/max | 0 / 1 us |

Note: count-only did not use the direct PSRAM payload path; it is a reference for PARLIO + BitScrambler callback cadence.

## Streaming Smoke Test

- `la-capture-pattern --sample-rate 5000000 --seconds 0.1`: pass
- `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`
- A longer 0.3s run showed `comp_overflow=33` once. This is recorded as an existing streaming-path sensitivity, not a direct result of the raw-memory timing diagnostics.

## Conclusions

1. The 74-76 number is largely a MiB/s vs MB/s display issue. The theoretical 40MHz x 16ch raw rate is exactly 80,000,000 B/s, which is 80.000 decimal MB/s but only 76.294 MiB/s.
2. Start/stop overhead strongly depresses whole-command averages. In the 8MB run, callback-window throughput was 79.538 MB/s, while start-to-stop-request was 39.673 MB/s and start-to-done was 19.956 MB/s.
3. The active callback-window throughput does reach approximately 80,000,000 B/s:
   - count-only: 79,973,641 B/s
   - direct PSRAM 8MB: 79,538,438 B/s
   - direct PSRAM 4MB: 78,930,672 B/s
4. Direct PSRAM DMA is therefore close enough to theoretical 40MHz x 16ch during the active receive window. The remaining small gap is most likely accounting granularity at first/last callbacks, descriptor delimiter cadence, and auto-stop timing, not a fundamental PSRAM bandwidth failure.
5. For product claims, this supports bounded raw burst capture into PSRAM. It does not solve continuous USB streaming, because the streaming path still has separate encode/queue/USB cadence limits.

## Next Suspected Bottleneck

For continuous streaming, the next bottleneck remains outside direct PSRAM DMA: ISR copy in the indirect streaming path, per-partial-block queue pressure, RAW frame staging, and USB aggregation cadence. The direct benchmark shows PARLIO + BitScrambler + direct PSRAM DMA can sustain the raw input window; streaming must avoid or amortize the extra copies and per-block work.
