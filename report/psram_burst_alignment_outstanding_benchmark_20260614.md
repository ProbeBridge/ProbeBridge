# PSRAM Burst / Alignment / Outstanding Benchmark

Date: 2026-06-14

## Purpose

Add parameterized PSRAM benchmark coverage for:

- chunk size: 64 B / 256 B / 1 KiB / 2 KiB / 4 KiB / 8 KiB / 32 KiB
- PSRAM buffer alignment: 64 B / 256 B / 2 KiB
- DMA request size: 2048 / 4095 / 8192 B
- AXI-GDMA burst size: 16 / 32 / 64 / 128 B
- async outstanding/backlog: 1 / 2 / 4 / 8
- whether the selected PSRAM address intentionally crosses a 2 KiB page

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added `HBPROBE_REQ_PSRAM_BENCH_CONFIG` to configure benchmark shape before running `HBPROBE_REQ_PSRAM_BENCH`.

The existing `psram-bench` command now accepts:

```bash
--chunk-bytes 64|256|1024|2048|4096|8192|32768
--dma-transfer-bytes 2048|4095|8192
--alignment-bytes 64|256|2048
--dma-burst 16|32|64|128
--outstanding 1|2|4|8
--page-cross
```

Added `psram-bench-matrix`, which prints CSV over the requested matrix. It supports `--limit` for short exploratory runs.

Important boundary: `--dma-transfer-bytes` controls the single `esp_async_memcpy()` request size. The public API still lets the IDF/GDMA driver build the actual descriptor chain. This is not a hand-written descriptor-ring benchmark yet.

To avoid relying only on API semantics, each result now includes AXI-DMA and HP-System register snapshots:

- `AXI_DMA.misc_conf`
- `AXI_DMA.weight_en`
- `AXI_DMA.arb_timeout`
- `AXI_DMA.in[0..2].conf.in_conf0`
- `AXI_DMA.out[0..2].conf.out_conf0`
- `AXI_DMA.in[0..2].conf.in_pri`
- `AXI_DMA.out[0..2].conf.out_pri`
- `HP_SYSTEM.tcm_ram_wrr_config`

These confirm the actual AXI-DMA burst selector and arbitration-related state.

## Key Test Commands

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench \
  --buffer-bytes 4194304 --iterations 2 \
  --chunk-bytes 32768 --dma-transfer-bytes 8192 \
  --alignment 64 --dma-burst 128 --outstanding 4 --quiet
```

```bash
code/hbprobe/tools/hbprobe_bulk.py psram-bench-matrix \
  --buffer-bytes 2097152 --iterations 1 \
  --outstanding-values 1,4 --limit 32 --quiet
```

The 32-point matrix was stopped early after 14 CSV lines because 64 B chunk intentionally creates very high per-request overhead and makes the full matrix slow. The implementation remains available for full sweeps.

## Register Confirmation

Observed AXI-DMA burst selector changes:

| Burst | in_conf0 ch0 | out_conf0 ch0 |
|---:|---:|---:|
| 16 B | `0x00000214` | `0x0000042c` |
| 32 B | `0x00000224` | `0x0000044c` |
| 64 B | `0x00000234` | `0x0000046c` |
| 128 B | `0x00000244` | `0x0000048c` |

This confirms 128 B burst is accepted and reaches the AXI-DMA registers on this ESP32-P4.

Other observed arbitration registers:

- `AXI_DMA.weight_en=0x00000000`
- `AXI_DMA.arb_timeout=0x00000000`
- `AXI_DMA.in_pri/out_pri=0`
- `HP_SYSTEM.tcm_ram_wrr_config=0x826ed93f`

## Focused Results

All rates are decimal B/s.

| DMA request | Burst | Outstanding | Alignment | Page-cross | Blocking PSRAM->PSRAM | Async PSRAM->PSRAM |
|---:|---:|---:|---:|---:|---:|---:|
| 2048 | 32 | 1 | 64 | no | 18,750,143 | 19,263,431 |
| 4095 | 128 | 4 | 64 | no | 33,028,616 | 43,643,840 |
| 8192 | 128 | 4 | 64 | no | 59,019,840 | 94,629,350 |
| 8192 | 128 | 4 | 2048 | no | 58,954,718 | 94,616,542 |
| 4095 | 128 | 4 | 64 | yes | 33,109,571 | 43,684,751 |
| 8192 | 128 | 8 | 64 | no | 59,006,555 | 94,680,617 |

Findings:

- Single DMA request size dominates DMA-copy throughput.
- 2048 B requests are much slower than 4095 B, and 8192 B is much faster.
- Async outstanding improves PSRAM->PSRAM significantly up to 4 inflight requests.
- Outstanding 8 did not materially improve over 4 for the 8192 B / 128 B burst case.
- 64 B vs 2 KiB alignment did not materially change the 8192 B / 128 B burst result in this sample.
- Intentional 2 KiB page crossing did not materially change the 4095 B / 128 B burst result in this sample.
- 64 B chunk makes internal DMA tests extremely slow because the benchmark limits internal-buffer request size to the chunk capacity; this is useful as a lower-bound overhead test, not a realistic high-throughput setting.

## Build / Flash / Regression

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: passed
- `idf.py build`: passed
- flashed to ESP32-P4 over `/dev/cu.usbmodem11301`: passed

Normal LA 5 MHz streaming regression:

- first run had intermittent `rx_overflow=6`, `comp_overflow=0`, `usb_overflow=0`
- clean retry passed:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=5`
  - `comp_ring_high_watermark=11`
  - `raw_direct_pack_avg/max=67/620 us`

## Conclusion

The current PSRAM bandwidth issue is not caused by AXI-GDMA burst being limited to 16/32/64 B; 128 B burst is supported and visible in the AXI-DMA registers.

The larger lever is transaction/request granularity and outstanding depth. With 8192 B requests, 128 B burst, and 4 outstanding async requests, PSRAM->PSRAM DMA reaches about 94.6 MB/s in this benchmark. This is still far below theoretical PSRAM pin bandwidth, but materially better than the earlier small-request DMA measurements.

Next step: implement a lower-level AXI-GDMA descriptor-ring benchmark that directly controls descriptor node payload size and descriptor burst enable, instead of going through `esp_async_memcpy()` request submission. That will separate driver/request overhead from raw AXI-GDMA/MSPI/PSRAM bandwidth.
