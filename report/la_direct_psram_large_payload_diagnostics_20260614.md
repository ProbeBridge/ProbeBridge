# LA Direct PSRAM Large Payload Diagnostics - 2026-06-14

Base commit: `66a01a5 la: benchmark direct parlio dma payload modes`

## Scope

This patch only changes raw-memory benchmark diagnostics for direct PARLIO DMA payload modes. Normal LA streaming remains on the existing production path:

- `partial_rx_en = true`
- `indirect_mount = true`
- normal receive size = 4096 bytes
- no RLE/RAW/AUTO policy change
- no RAW pack kernel change
- no USB aggregation or LA frame protocol change
- no BitScrambler program change

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_direct_psram_large_payload_diagnostics_20260614.md`

## Implementation

Added direct raw-memory setup diagnostics:

| Field | Meaning |
| --- | --- |
| `raw_mem_setup_stage` | setup state machine stage |
| `raw_mem_setup_error` | last setup `esp_err_t` |
| `raw_mem_setup_error_line` | firmware source line that recorded the error |
| `raw_mem_payload_alloc_ok` | payload allocation succeeded |
| `raw_mem_psram_free_before` / `raw_mem_psram_largest_before` | PSRAM heap state before allocation |
| `raw_mem_psram_free_after_alloc` / `raw_mem_psram_largest_after_alloc` | PSRAM heap state after allocation |
| `raw_mem_receive_call_entered` | `parlio_rx_unit_receive()` was entered |
| `raw_mem_receive_call_result` | `parlio_rx_unit_receive()` return code |
| `raw_mem_first_callback_seen` | first partial callback observed |
| `raw_mem_est_descriptor_count` | estimated descriptor count using 4095-byte GDMA chunks |
| `raw_mem_est_descriptor_max_len` | descriptor max payload length estimate |

Setup stage definitions:

| Stage | Meaning |
| --- | --- |
| 0 | idle |
| 1 | payload allocation requested |
| 2 | payload allocation success |
| 3 | cache-line alignment / pointer validation success |
| 4 | PARLIO RX unit/config prepared |
| 5 | `parlio_rx_unit_receive()` entered |
| 6 | `parlio_rx_unit_receive()` returned success |
| 7 | start path completed |
| 8 | first partial callback observed |
| 9 | capture running |
| 10 | auto-stop requested |
| 11 | stop completed |

Host changes:

- Added `hbprobe_bulk.py la-bench-raw-mem --setup-only`.
- Extended status parser/printing for setup diagnostics.
- If a start control request returns a USB pipe error, the host now reads and prints LA status so clean firmware rejections are visible.

## Key Finding

The failure is not simple PSRAM allocation failure. 2MB, 3MB, 4MB, 6MB, and 8MB PSRAM payload allocations succeed and leave large PSRAM free blocks.

The failing path is descriptor/link setup. ESP-IDF PARLIO RX uses `parlio_rx_mount_transaction_buffer()` with a stack variable-length array:

```c
gdma_buffer_mount_config_t mount_config[required_node_num] = {};
```

`addr2line` from the captured crash:

| Address | Symbol |
| --- | --- |
| `0x4ff1b9c2` | `parlio_rx_mount_transaction_buffer()` at `esp_driver_parlio/src/parlio_rx.c:149` |
| `0x4ff1b970` | `parlio_rx_mount_transaction_buffer()` at `esp_driver_parlio/src/parlio_rx.c:134` |

Observed crash before adding the guard:

- payload: 2MB direct PSRAM
- log: `raw memory direct payload: mode=6 addr=0x480166c0 bytes=2097152 caps=0x0000040c`
- panic: `Guru Meditation Error: Core 1 panic'ed (Stack protection fault)`
- task: `TinyUSB`

Interpretation: the vendor control callback runs in the TinyUSB task. At 2MB the estimated descriptor count is 513. Creating the VLA on the TinyUSB task stack overflows the stack before the first partial callback.

## Guard

Added a benchmark-only preflight guard:

- `HBPROBE_LA_RAW_MEM_DIRECT_SETUP_DESC_GUARD = 384`
- If estimated descriptor count exceeds this threshold, direct raw-memory benchmark start returns `ESP_ERR_NOT_SUPPORTED` before creating PARLIO/GDMA links.
- Normal streaming is unaffected.

This converts the previous USB I/O error + device reboot into a clean, readable status:

- `setup_stage = 3`
- `setup_error = 0x106` (`ESP_ERR_NOT_SUPPORTED`)
- `receive_enter = 0`
- `first_cb = 0`

## Payload Sweep

Command shape:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode direct-psram-dma \
  --sample-rate 10000000 --target-bytes <N> --buffer-bytes <N> \
  --rx-bytes 32768 --auto-stop --setup-only --quiet
```

| Payload | Alloc | PSRAM largest after alloc | Est. descriptors | Receive entered | Result |
| --- | --- | ---: | ---: | ---: | --- |
| 1MB | yes | 31,981,568 | 257 | yes | setup-only success |
| 2MB | yes | 30,932,992 | 513 | no | guarded, `ESP_ERR_NOT_SUPPORTED` |
| 3MB | yes | 29,884,416 | 769 | no | guarded, `ESP_ERR_NOT_SUPPORTED` |
| 4MB | yes | 28,835,840 | 1025 | no | guarded, `ESP_ERR_NOT_SUPPORTED` |
| 6MB | yes | 26,738,688 | 1537 | no | guarded, `ESP_ERR_NOT_SUPPORTED` |
| 8MB | yes | 24,641,536 | 2049 | no | guarded, `ESP_ERR_NOT_SUPPORTED` |

## Regression Tests

Build:

- `idf.py build`: pass
- flashed via `/dev/cu.usbmodem11401`: pass

Direct internal DMA regression after cold reset:

| Test | Result |
| --- | --- |
| 40MHz, 64KB internal payload, 4MB target | pass |
| `rx_overflow` | 0 |
| observed bytes | 4,198,329 |
| effective B/s | ~76.7 MB/s |
| `edata_oor` | 0 |
| descriptor wraps | 67 |

Direct PSRAM DMA 1MB regression:

| Test | Result |
| --- | --- |
| 40MHz, 1MB PSRAM payload, 4MB target | pass |
| `rx_overflow` | 0 |
| observed bytes | 4,198,329 |
| effective B/s | ~75.5 MB/s |
| `edata_oor` | 0 |
| descriptor wraps | 4 |

Normal 5MHz streaming regression:

| Test | Result |
| --- | --- |
| 5MHz, 1s, pattern capture | pass on final clean run |
| `rx_overflow` | 0 |
| `comp_overflow` | 0 |
| `usb_overflow` | 0 |
| PC throughput | ~11.17 MB/s |
| RAW frames | 4892 |
| RAW pack avg/max | 68/285 us |

Note: some repeated 5MHz runs still showed small intermittent `rx_overflow`/`comp_overflow` when run immediately after other stress benchmarks. This appears to be existing queue/internal-memory pressure behavior, not caused by the direct PSRAM diagnostics. The final clean run after the diagnostic field reset passed.

## Descriptor / Link Diagnostics

From ESP-IDF:

- `parlio_rx_unit_config_t::max_recv_size` decides the DMA node count.
- PARLIO uses `PARLIO_DMA_DESCRIPTOR_BUFFER_MAX_SIZE = 4095`.
- `parlio_rx_create_dma_link()` allocates a GDMA link list sized from `max_recv_size`.
- `parlio_rx_mount_transaction_buffer()` creates a stack VLA sized by `required_node_num`.
- `rx-bytes=32768` controls EOF/partial cadence, not the monolithic payload descriptor count.

Therefore a 4MB direct payload needs roughly `ceil(4194304 / 4095) = 1025` descriptors and is not safe through the current public driver path from the TinyUSB control task.

## Conclusion

`direct-psram-dma` works semantically: with 1MB payload, `edata->data` stays inside the app-owned PSRAM payload and 40MHz x 16ch observes roughly 75 MB/s without ISR copy.

Large monolithic direct PSRAM payloads fail because the current ESP-IDF PARLIO driver mounts many descriptors using stack memory in the caller task. This happens before the first callback, so it is setup/link behavior, not runtime capture bandwidth.

## Recommendation

For deep raw burst capture, do not use one monolithic multi-MB payload through the current public PARLIO API from a USB control callback.

Next viable designs:

1. Driver-level fix: replace the stack VLA in `parlio_rx_mount_transaction_buffer()` with heap/internal allocation or a bounded reusable mount array.
2. Segmented app-owned PSRAM descriptor ring: multiple 512KB or 1MB segments, explicit segment/wrap reporting, and no giant per-call VLA.
3. Dedicated benchmark worker task with a larger stack can be used as an interim diagnostic, but it does not solve the underlying driver VLA scaling risk.

Product implication: 1MB circular direct PSRAM DMA is valid for proving high-rate raw capture feasibility. Multi-MB bounded raw burst depth needs a driver patch or segmented descriptor strategy before it can be claimed as a robust product feature.
