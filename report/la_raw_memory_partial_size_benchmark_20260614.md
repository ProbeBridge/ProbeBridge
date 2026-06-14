# LA Raw Memory Partial Size Benchmark - 2026-06-14

Base commit: `69edf86 la: add autostop raw memory benchmark`

## Scope

This patch adds a benchmark-only `rx-bytes` control for raw-memory PARLIO benchmarks. It does not change normal LA streaming, RAW/RLE/AUTO policy, RAW pack kernels, USB aggregation, BitScrambler code, or the LA host frame protocol.

Production defaults remain:

- `on_partial_receive`
- `partial_rx_en = true`
- `indirect_mount = true`
- normal streaming receive size = `4096` bytes

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added vendor command:

- `HBPROBE_REQ_LA_RAW_MEM_SET_RX_BYTES = 0x46`

Added host option:

```bash
hbprobe_bulk.py la-bench-raw-mem --rx-bytes 4096|8192|16384|32768
```

Firmware behavior:

- Applies only to `HBPROBE_LA_BENCH_RAW_MEM_COUNT_ONLY` and `HBPROBE_LA_BENCH_RAW_MEM_COPY_PSRAM`.
- Valid values are exactly `4096`, `8192`, `16384`, `32768`.
- The selected value is used for:
  - `parlio_rx_unit_config_t.max_recv_size`
  - soft delimiter `eof_data_len`
  - `parlio_rx_unit_receive(..., size, ...)`
  - benchmark PARLIO payload allocation
- Payload allocation is 64-byte aligned internal DMA memory.
- Large benchmark payloads are freed on raw-memory benchmark stop.
- Firmware raw-memory default is restored to `4096` after stop; host also sends `--rx-bytes` before each benchmark start.

Added status field:

- `raw_mem_rx_bytes`

## Build And Flash

Build command:

```bash
source ~/esp/esp-idf/export.sh && idf.py build
```

Result: pass.

Flash command:

```bash
source ~/esp/esp-idf/export.sh && idf.py -p /dev/cu.usbmodem11401 flash
```

Result: pass.

## Count-Only 40MHz

Command form:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode count --sample-rate 40000000 --seconds 1 --rx-bytes <N> --quiet
```

| rx-bytes | captured B/s | callbacks | block min/avg/max | rx_overflow |
|---:|---:|---:|---:|---:|
| 4096 | 79.8 MB/s | 39323 | 2041 / 2047 / 2048 | 0 |
| 8192 | 79.9 MB/s | 29461 | 2048 / 2730 / 4032 | 0 |
| 16384 | 79.9 MB/s | 24580 | 2112 / 3276 / 4032 | 0 |
| 32768 | 80.0 MB/s | 22324 | 2240 / 3640 / 4032 | 0 |

Observation: larger receive transactions reduce callback cadence, but the largest partial callback remains about `4032` bytes. This points to the GDMA descriptor/node size limit rather than BitScrambler or the application buffer size.

## Copy-To-PSRAM 20MHz, 4MB Target

Command form:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode copy-psram --sample-rate 20000000 \
  --seconds 2 --buffer-bytes 4194304 --target-bytes 4194304 --auto-stop \
  --rx-bytes <N> --quiet
```

| rx-bytes | effective B/s | copy B/s | callbacks | block min/avg/max | rx_overflow | buffer_overflow |
|---:|---:|---:|---:|---:|---:|---:|
| 4096 | 39.1 MB/s | 38.7 MB/s | 2049 | 2041 / 2047 / 2048 | 0 | 0 |
| 8192 | 38.6 MB/s | 38.3 MB/s | 1537 | 2048 / 2731 / 4032 | 0 | 0 |
| 16384 | 38.9 MB/s | 38.6 MB/s | 1281 | 2112 / 3277 / 4032 | 0 | 0 |

All runs completed by auto-stop with `reason=1` target reached.

## Copy-To-PSRAM 40MHz, 4MB Target

| rx-bytes | effective B/s | copy B/s | callbacks | block min/avg/max | rx_overflow | buffer_overflow |
|---:|---:|---:|---:|---:|---:|---:|
| 4096 | 49.0 MB/s | 47.6 MB/s | 2049 | 2041 / 2047 / 2048 | 0 | 0 |
| 8192 | 55.9 MB/s | 54.8 MB/s | 1537 | 2048 / 2731 / 4032 | 0 | 0 |
| 16384 | 59.3 MB/s | 57.8 MB/s | 1281 | 2112 / 3277 / 4032 | 0 | 0 |
| 32768 | 59.0 MB/s | 57.4 MB/s | 1153 | 2240 / 3641 / 4032 | 0 | 0 |

`16384` and `32768` are both stable. `32768` gives the lowest callback count, while this run showed `16384` slightly higher 4MB effective throughput.

## Copy-To-PSRAM 40MHz, 8MB Target

Best low-callback setting tested: `rx-bytes=32768`.

| rx-bytes | effective B/s | copy B/s | callbacks | block min/avg/max | rx_overflow | buffer_overflow |
|---:|---:|---:|---:|---:|---:|---:|
| 32768 | 60.6 MB/s | 59.9 MB/s | 2305 | 2240 / 3641 / 4032 | 0 | 0 |

The bounded capture completed and auto-stopped at the 8MB target.

## Normal 5MHz Streaming Regression

Normal streaming still uses `raw_block_size=4096` and `raw_mem_rx_bytes=4096` after the benchmark stop path resets the raw-memory setting.

Representative clean run:

| sample rate | rx_overflow | comp_overflow | usb_overflow | raw_ring_hw | comp_ring_hw | throughput |
|---:|---:|---:|---:|---:|---:|---:|
| 5MHz | 0 | 0 | 0 | 4/8 | 11/32 | 11.17 MB/s |

Additional observation: repeated 5MHz regression runs showed intermittent queue pressure in two runs (`rx_overflow=2, comp_overflow=29` once; `comp_overflow=6` once). Several immediate retries were clean. This patch does not change the normal streaming PARLIO receive size or encode/USB path, so the intermittent result is most likely the existing marginal 5MHz streaming queue/cadence behavior rather than this benchmark-only option. It should still be tracked before treating 5MHz streaming as fully robust.

## Conclusion

- Larger raw-memory benchmark receive sizes reduce callback cadence.
- The partial callback max size remains about `4032` bytes, so larger transactions are still split by the PARLIO/GDMA descriptor layer.
- 40MHz count-only capture sustains about `80MB/s` with `rx_overflow=0`.
- 40MHz bounded copy-to-PSRAM completes 4MB and 8MB targets with `rx_overflow=0`, but effective copy throughput is about `55-60MB/s`, below the theoretical `80MB/s` input rate.
- The current limit for bounded raw memory capture is not callback frequency alone; PSRAM copy bandwidth and ISR copy cost remain significant.
- Larger nodes look safe for benchmark use. They are not yet a complete fix for normal continuous streaming.

## Recommended Next Patch

Investigate direct DMA ownership or driver-level buffer rotation for raw-memory capture. If direct DMA-to-PSRAM is not viable with no-gap semantics, the next practical step is reducing ISR copy cost and moving from ISR memcpy to task-level block ownership while preserving continuous PARLIO RX.
