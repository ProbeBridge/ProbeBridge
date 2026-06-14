# LA PARLIO RX heap mount_config diagnostics

Date: 2026-06-14

Base commit: `359968c la: diagnose large direct psram dma payloads`

## Files changed

- Local ESP-IDF tree: `/Users/franklong/esp/esp-idf/components/esp_driver_parlio/src/parlio_rx.c`
- ProbeBridge: `code/hbprobe/main/hbprobe_la.c`
- ProbeBridge report artifact: `report/esp-idf-parlio-rx-heap-mount-config-20260614.patch`

## Driver patch

`parlio_rx_mount_transaction_buffer()` used a stack VLA:

```c
gdma_buffer_mount_config_t mount_config[required_node_num] = {};
```

The local diagnostic patch allocates this array from internal heap instead:

```c
gdma_buffer_mount_config_t *mount_config = heap_caps_calloc(required_node_num,
                                                            sizeof(gdma_buffer_mount_config_t),
                                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
```

On allocation failure the function logs and returns `0`, then frees `mount_config` after `gdma_link_mount_buffers()`. The function returns `size_t`, so it cannot return `ESP_ERR_NO_MEM` without a larger IDF internal API change.

ProbeBridge benchmark descriptor guard was raised:

```c
HBPROBE_LA_RAW_MEM_DIRECT_SETUP_DESC_GUARD: 384 -> 4096
```

This is enough for an 8MB direct payload, estimated at 2049 GDMA descriptors with 4095-byte max descriptor payload.

## Build and Flash

- `idf.py build`: PASS
- `idf.py -p /dev/cu.usbmodem11101 flash`: PASS
- App size: `0xb2b70`, 30% free in the smallest app partition

## Setup-Only Sweep

Command shape:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode direct-psram-dma \
  --sample-rate 10000000 --target-bytes N --buffer-bytes N \
  --rx-bytes 32768 --auto-stop --setup-only --quiet
```

| Payload | Target | Descriptor estimate | setup_stage | receive_result | first_cb | Result |
|---:|---:|---:|---:|---:|---:|---|
| 1MB | 1MB | 257 x 4095 | 11 | 0 | 0 | PASS |
| 2MB | 2MB | 513 x 4095 | 11 | 0 | 0 | PASS |
| 4MB | 4MB | 1025 x 4095 | 11 | 0 | 0 | PASS |
| 8MB | 8MB | 2049 x 4095 | 11 | 0 | 0 | PASS |

Before the IDF patch, 2MB+ was blocked by stack pressure from the VLA. After the patch, 4MB and 8MB direct PSRAM receive setup both enter and return from `parlio_rx_unit_receive()` successfully.

## 40MHz Direct PSRAM Capture

Command shape:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode direct-psram-dma \
  --sample-rate 40000000 --target-bytes N --buffer-bytes N \
  --rx-bytes 32768 --auto-stop --quiet
```

| Payload | Target | Captured bytes | Effective B/s | rx_overflow | edata OOR | wraps | callbacks | partial min/avg/max | callback avg/max us |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1MB | 1MB | 1,052,601 | 64,269,202 | 0 | 0 | 1 | 290 | 256/3629/4032 | 0/3 |
| 2MB | 2MB | 2,101,177 | 70,575,607 | 0 | 0 | 1 | 577 | 505/3641/4032 | 0/3 |
| 4MB | 4MB | 4,198,329 | 74,120,423 | 0 | 0 | 1 | 1153 | 505/3641/4032 | 0/4 |
| 8MB | 8MB | 8,392,633 | 76,095,356 | 0 | 0 | 1 | 2305 | 505/3641/4032 | 0/3 |

Additional target-below-payload checks:

| Payload | Target | Captured bytes | Effective B/s | rx_overflow | wraps |
|---:|---:|---:|---:|---:|---:|
| 4MB | 4MB - 32768 | 4,165,561 | 74,187,625 | 0 | 1 |
| 8MB | 8MB - 32768 | 8,359,865 | 76,011,210 | 0 | 1 |

## No-Gap Indicators

- `rx_overflow=0` for all direct PSRAM 1/2/4/8MB runs.
- `edata_out_of_range_count=0` for all runs.
- First callback is seen in capture mode.
- Partial blocks remain around 4KB max, with average around 3641 bytes at 40MHz direct PSRAM.
- Effective direct PSRAM DMA observation improves with larger payload size and reaches about 76MB/s at 8MB, close to the 80MB/s theoretical 40MHz x 16ch raw stream.

`wraps=1` remains even when target is slightly below payload size. This benchmark should still be treated as a circular DMA payload view, not a strict single-owner bounded burst. It proves large app-owned PSRAM direct DMA setup and high-rate observation, but not yet a clean ownership handoff model.

## Regression

Direct internal DMA regression:

| Mode | Rate | Payload | Target | Observed | Effective B/s | rx_overflow | wraps | Result |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| direct-internal-dma | 40MHz | 64KB | 4MB | 4,198,329 | 76,297,186 | 0 | 67 | PASS |

Direct PSRAM 1MB circular regression:

| Mode | Rate | Payload | Target | Observed | Effective B/s | rx_overflow | wraps | Result |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| direct-psram-dma | 40MHz | 1MB | 4MB | 4,198,329 | 75,529,891 | 0 | 4 | PASS |

Normal streaming regression:

| Mode | Rate | rx_overflow | comp_overflow | usb_overflow | raw_ring_hwm | comp_ring_hwm | Result |
|---|---:|---:|---:|---:|---:|---:|---|
| normal LA streaming | 5MHz | 0 | 0 | 0 | 5/8 | 9/32 | PASS |

The normal LA production path stayed unchanged:

- `partial_rx_en=true`
- `indirect_mount=true`
- normal receive size remains 4096

## Risks

This IDF patch is diagnostic, not upstream-quality production code:

- The patched function returns `size_t`, so allocation failure is reported as `0`, not `ESP_ERR_NO_MEM`.
- The helper may be used from ISR-driven paths in other receive flows. Allocating heap inside such a path is not a safe general fix.
- A production-quality IDF patch should preallocate/reuse mount config storage in task context, propagate allocation failure explicitly, or avoid building a per-node temporary array for large transactions.

## Recommendation

Keep this local patch for diagnosis and product feasibility work. File an upstream Espressif issue/patch for the stack VLA in PARLIO RX. For HBPN product firmware, do not rely on this exact heap allocation as the final fix; use a preallocated internal mount-config workspace or a segmented descriptor-ring design.

The test result means 4MB/8MB monolithic direct PSRAM payloads can start and capture after removing the VLA stack pressure. A segmented app-owned PSRAM descriptor ring is still needed if we want robust block ownership, no overwrite ambiguity, and streamable burst segments.
