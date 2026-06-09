# ESP32-P4 HBProbe SWD/SWO Progress - 2026-06-09

## Firmware changes

- ESP32-P4 `ESP_LDO_VO4` is configured to 3.3 V at the start of `app_main()`.
  This powers the board `VDDPST_5` domain used by GPIO47/GPIO48, so SWDIO and
  SWCLK are now 3.3 V signals instead of 1.8 V.
- `main` component dependencies were made explicit for ESP-IDF 6:
  `esp_driver_gpio`, `esp_driver_uart`, `esp_hw_support`, `esp_mm`, `esp_timer`.
- CMSIS-DAP SWD slow delay was fixed. The old empty delay loop could be
  optimized away under `-O3`; it now uses a volatile counter and `__NOP()`.
- `DELAY_SLOW_CYCLES` was calibrated to 7 from logic analyzer captures.
- SWO UART RX on P4 is now lazy-started. GPIO53/UART2 RX is installed only when
  CMSIS-DAP `SWO_Control(active)` is requested, preventing continuous target SWO
  traffic from interrupting normal SWD bitbang operation.
- H750 SWO test firmware was changed to write ITM stimulus data non-blocking,
  so it exits the burst when ITM port 0 is not ready instead of spinning forever.

## Verification

- ESP32-P4 build and flash to COM23 succeeded.
- H750 was detected through CMSIS-DAP v2 before target SWO firmware entered its
  current running state:
  - VID:PID `0x0d28:0x0205`
  - CMSIS-DAP v2 bulk backend
  - SWD DPIDR `0x6ba02477`
  - Cortex-M7 detected
  - H750 test image was programmed and verified once.
- Logic analyzer captures were converted to DSView DSL using
  `skill/sr_to_dsview_fast.py`.

## Timing captures

- `capture/h750_swd/h750_swd_vo4_3v3_openocd_20260609_095542.dsl`
  - Before delay-loop fix.
  - SWCLK burst was much faster than requested because OpenOCD target script
    overrode the adapter speed to 1.8 MHz and the firmware delay loop was
    ineffective.
- `capture/h750_swd/h750_swd_100khz_calibrated_20260609_100422.dsl`
  - After delay-loop fix and calibration.
  - OpenOCD command places `adapter speed 100` after `target/stm32h7x.cfg`.
  - OpenOCD reports `clock speed 100 kHz`.
  - LA analysis reports SWCLK burst average `104.087 kHz`, median `104.384 kHz`.
  - Duty is about `61.6%` high / `38.4%` low.
- `capture/h750_swd/h750_swd_delayfix_openocd_20260609_100119.dsl`
  - Shows CH10/SWO edges, confirming the H750 test firmware generated SWO.

## Current blocker

After the H750 SWO test firmware started running, OpenOCD can still read the SWD
DP IDCODE but cannot complete AP/CPU examination:

- SWD DPIDR read still returns `0x6ba02477`.
- `dap init` / AP memory access fails before H750 can be reprogrammed.
- Because HBProbe basic currently has no target nRESET line connected, OpenOCD
cannot force a reliable target reset through hardware.

Next required hardware action: power-cycle the H750 target board only, then
immediately re-flash the rebuilt non-blocking H750 SWO firmware through HBProbe.
