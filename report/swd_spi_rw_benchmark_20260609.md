# HB Probe SPI-Mode SWD Read/Write Benchmark - 2026-06-09

## Scope

This test measures the current firmware's SWD read/write throughput with the SPI3 SWD sequence accelerator enabled.

Important limitation:

- The current SPI3 backend accelerates only output-only `SWJ_Sequence` and `SWD_Sequence`.
- Real SWD read/write transactions still use the GPIO bitbang `SWD_Transfer` path for request, turnaround, ACK, data, parity, and idle cycles.
- Therefore this benchmark is the current complete SWD link throughput with SPI mode enabled, not the future fully SPI-assisted SWD data-phase limit.

## Test Method

Tool:

- `skill/benchmark_swd_spi_openocd.py`

Target:

- STM32H750 board connected to HB Probe Basic.
- Test memory: H750 SRAM/DTCM at `0x20001000`.
- Data is written with OpenOCD `load_image`, read back with `dump_image`, and byte-compared by the Python script.

Command pattern:

```text
python .\skill\benchmark_swd_spi_openocd.py --spi-accel on --spi-khz 1000 --adapter-khz 100,500,1000,1800,2500,4000,6000,8000,12000 --address 0x20001000 --size 0x10000
```

## Results

64 KiB sweep with SPI sequence acceleration enabled at 1 MHz:

| Requested adapter | OpenOCD reported SWCLK | Write MB/s | Read MB/s | Verify |
| ---: | ---: | ---: | ---: | --- |
| 100 kHz | 1800 kHz | 0.0494 | 0.0484 | OK |
| 500 kHz | 1800 kHz | 0.0493 | 0.0481 | OK |
| 1000 kHz | 1800 kHz | 0.0493 | 0.0480 | OK |
| 1800 kHz | 1800 kHz | 0.0492 | 0.0483 | OK |
| 2500 kHz | 1800 kHz | 0.0489 | 0.0480 | OK |
| 4000 kHz | 1800 kHz | 0.0488 | 0.0481 | OK |
| 6000 kHz | 1800 kHz | 0.0492 | 0.0483 | OK |
| 8000 kHz | 1800 kHz | 0.0493 | 0.0482 | OK |
| 12000 kHz | 1800 kHz | 0.0492 | 0.0483 | OK |

GPIO-mode comparison:

| Mode | Requested adapter | OpenOCD reported SWCLK | Write MB/s | Read MB/s | Verify |
| --- | ---: | ---: | ---: | ---: | --- |
| GPIO | 1000 kHz | 1800 kHz | 0.0485 | 0.0481 | OK |
| GPIO | 8000 kHz | 1800 kHz | 0.0491 | 0.0480 | OK |

SPI sequence clock comparison at requested adapter 8000 kHz:

| SPI sequence clock | OpenOCD reported SWCLK | Write MB/s | Read MB/s | Verify |
| ---: | ---: | ---: | ---: | --- |
| 10 MHz | 1800 kHz | 0.0493 | 0.0482 | OK |
| 60 MHz | 1800 kHz | 0.0496 | 0.0479 | OK |

Large-block sanity run:

| Size | SPI sequence clock | OpenOCD reported SWCLK | Write MB/s | Read MB/s | Verify |
| ---: | ---: | ---: | ---: | ---: | --- |
| 114688 bytes | 60 MHz | 1800 kHz | 0.0526 | 0.0519 | OK |

Result JSON files:

- `skill\swd_spi_rw_benchmark_results.json`
- `skill\swd_gpio_rw_benchmark_results.json`
- `skill\swd_spi_rw_benchmark_spi10m.json`
- `skill\swd_spi_rw_benchmark_spi60m.json`
- `skill\swd_spi_rw_benchmark_large.json`

## Findings

- Current complete SWD read/write limit is about `0.05 MB/s`.
- SPI sequence acceleration does not improve SRAM read/write throughput yet, because read/write is dominated by GPIO `SWD_Transfer`.
- OpenOCD reports `clock speed 1800 kHz` for all requested adapter speeds in this test, so adapter speed requests above or below that do not change throughput.
- Increasing the SPI sequence clock from 1 MHz to 10 MHz or 60 MHz does not materially change read/write throughput.

## Next Optimization Work

To raise SWD read/write throughput, the hot path must move beyond output-only sequence acceleration:

1. Add a SPI-assisted write transaction path:
   - request byte through SPI
   - turnaround/ACK on GPIO
   - write data plus parity through SPI
2. Add a SPI-assisted read transaction path if feasible:
   - request byte through SPI
   - turnaround/ACK and data read need either GPIO sampling, RMT/parlio-style sampling, or a carefully timed SPI half-duplex input path
3. Batch AP memory accesses in firmware-side DAP transfer handling to reduce per-command USB/OpenOCD overhead.
4. Expose actual GPIO SWD clock and selected SPI clock in a vendor status command so host benchmarks do not have to infer speed from OpenOCD logs.
