# LA Direct-PSRAM Marker Pins, 2026-06-18

## Goal

Add temporary dedicated-IO marker outputs around the LA direct-PSRAM backend so external LA captures can show callback/segment/stop pipeline overlap and latency.

## Pin Selection

Board reference:

- `downloads/ESP32-P4/official_materials/devkit/esp-dev-kits-en-master-esp32p4.pdf`
- ESP32-P4-Function-EV-Board v1.4 Header Block, PDF pages 41/42.

Rejected pins:

- GPIO49/50/51: not available on the v1.4 J1 header.
- GPIO45/46/47/48: exposed, but used by the current `s_la_data_gpios` LA input table.
- GPIO30/31: not exposed on the v1.4 J1 header.

Temporary marker mapping:

| Marker | GPIO | Meaning |
| --- | ---: | --- |
| callback | 26 | PARLIO partial receive callback is active |
| segment | 27 | direct-PSRAM segment bookkeeping/counter update |
| stop-latency | 32 | auto-stop requested from ISR |
| stop-body | 33 | `hbprobe_la_stop()` direct-PSRAM stop body is active |

GPIO32/33 overlap with historical SWD debug marker definitions, but this test path is LA-only. The direct-PSRAM marker code may temporarily release the SWD dedicated bundle if all dedicated channels are already allocated, then restore SWD dedicated IO when the LA run stops.

## Code

Changed file:

- `code/hbprobe/main/hbprobe_la.c`

Implementation summary:

- Creates a 4-output dedicated GPIO bundle only for direct raw memory benchmark modes.
- Marker writes use `dedic_gpio_cpu_ll_write_mask()` from the PARLIO callback hot path.
- Marker bundle is initialized immediately before `parlio_rx_unit_receive()`.
- Marker bundle is cleared/released when the direct-PSRAM run stops or receive startup fails.

## Validation

Build:

```text
idf.py -C code\hbprobe build
result: OK
hbprobe.bin size: 0x9ace0
app partition free: 0x65320 bytes, 40%
```

Flash:

```text
idf.py -C code\hbprobe -p COM23 flash
result: OK
chip: ESP32-P4 revision v1.0
```

Runtime trigger command:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-bench-raw-mem --mode direct-psram-dma --sample-rate-hz 40000000 --buffer-bytes 1048576 --target-bytes 1048576 --rx-bytes 32768 --auto-stop --seconds 1 --quiet
```

Key result:

| Metric | Value |
| --- | ---: |
| setup_error | 0 |
| marker init status via `gpio_trigger_error` | 0 |
| observed bytes | 1,052,601 |
| RX overflow | 0 |
| callback count | 290 |
| callback avg/max | 1 us / 5 us |
| callback-window rate | 75.611 MB/s |
| effective capture rate | 62.280 MB/s |
| direct mode | PSRAM DMA |
| descriptor wraps | 1 |

No scripted waveform capture was taken in this step; external LA observation is expected on GPIO26/27/32/33.

## Next Step

Use external LA to capture GPIO26/27/32/33 during the same runtime trigger command. The overlap to inspect is:

- GPIO26 high windows show ISR callback residency.
- GPIO27 high windows nested inside GPIO26 show segment accounting cost.
- GPIO32 rising edge marks ISR auto-stop request.
- GPIO33 high window shows stop-body cost after the stop task runs.

This should make callback density, stop latency, and backend pipeline efficiency visible without relying only on firmware counters.
