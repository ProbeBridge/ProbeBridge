# SWD force SPI-mode fast GPIO - 2026-06-12

## User Observation

User measured on the previous build:

- request 8 clocks end to GPIO32 rising: `2.2 us`
- ACK OK to RDATA marker width: `1.25 us`
- RX32 complete/data_buf read to GPIO32 high: `2.27 us`
- GPIO32 high to low before parity: `1.3 us`
- turnaround+ACK and 1-bit parity clocks are still about `1 MHz`

User noted that if no delay is inserted, the GPIO bitbang path should be closer to `2 MHz`, which had been achieved before.

## Delay Answer

The code has two GPIO paths:

- slow path: `SW_CLOCK_CYCLE()` / `SW_READ_BIT()` includes `PIN_DELAY_*()`
- fast path: `SW_CLOCK_CYCLE_FAST()` / `SW_READ_BIT_FAST()` has no explicit delay, no NOP loop, and only does GPIO register writes/reads

Before this change, SPI mode fast GPIO was still gated by:

- `DAP_Data.nominal_clock >= 5 MHz`
- in some RX paths, `DAP_Data.fast_clock != 0`

This build removes those gates for SPI modes. If `io_mode != HBPROBE_SWD_IO_GPIO_ONLY`, remaining GPIO bits now force the fast path regardless of `nominal_clock` / `fast_clock`.

## Change

In `SWD_Transfer`:

- `fast_gpio = (io_mode != HBPROBE_SWD_IO_GPIO_ONLY)`
- RX32 pre-arm no longer requires `DAP_Data.fast_clock != 0`
- RX32+GPIO parity path no longer requires `DAP_Data.fast_clock != 0`

This keeps GPIO-only mode unchanged while ensuring SPI-accelerated mode never accidentally uses the delayed GPIO macros for turnaround/ACK/parity phases.

## Verification

Build:

- command: `idf.py build`
- result: passed

Flash:

- command: `idf.py -p COM23 flash`
- result: passed

OpenOCD IDCODE smoke:

- command: `python skill\swd_openocd_stimulus.py --io-mode spi-rx32 --spi-khz 10000 --adapter-khz 10000 --log skill\captures\swd_force_spi_fast_gpio_10m_20260612.openocd_smoke.log`
- result: passed
- DPIDR: `0x6ba02477`

SRAM benchmark:

- command: `python skill\benchmark_h750_ram_openocd.py 10000 --timeout 180`
- address: `0x24000000`
- length: `0x80000`
- write: `2.607958 s`, `0.201 MB/s`
- read: `3.090492 s`, `0.170 MB/s`
- verify: passed
- result: `skill/h750_ram_rw_10000k_20260612_165752/result.json`

Benchmark is essentially unchanged from the previous build. The purpose of this change is to remove ambiguity in waveform analysis.

## Next Diagnosis

If LA still shows about `1 MHz` on turnaround/ACK/parity after this build, the delay macros are not the reason. The likely causes are then:

- raw GPIO register write/read latency on ESP32-P4
- marker overhead around the measured edge
- loop/control overhead around single-bit GPIO operations
- the remaining SPI/GPIO phase switch structure

The next useful test is to add a standalone tight SWCLK toggle microbenchmark on IO7 using the same `GPIO.out_w1tc/out_w1ts` writes, without SWD protocol code, to measure the real maximum CPU GPIO toggle rate on this board/clock.
