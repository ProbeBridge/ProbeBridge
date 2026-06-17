# 2026-06-17 L452 nRESET/Halt Fix

## Scope

Target board was changed to STM32L452.  The immediate task was to recover stable OpenOCD halt/reset-halt through HBProbe before continuing the L452 RAM benchmark and hbprobe adapter queue work.

## Wiring Used

- P4 SWDIO: GPIO8
- P4 SWCLK: GPIO7
- P4 T_NRST: GPIO6
- L452 NRST is weakly pulled up on target side.

## Root Cause

OpenOCD and native CMSIS-DAP status both showed the reset pin low while SWD itself could still read DPIDR:

- `skill/openocd_l452_resetdiag_04_native_cmsisdap_halt.log`
- Key lines:
  - `nRESET = 0`
  - `SWD DPIDR 0x2ba01477`
  - `Examination succeed`
  - `timed out while waiting for target halted`

Direct vendor GPIO tests proved GPIO6 could be driven and read high/low through the normal GPIO path.  The failure was specific to the CMSIS-DAP nRESET path when dedicated GPIO SWD mode was active.

The firmware had included nRESET/GPIO6 in the dedicated GPIO bundle.  That path did not reliably mirror or drive the physical GPIO6 reset pad for CMSIS-DAP reset status/control.  nRESET is not on the SWD bit hot path, so keeping it on dedicated GPIO has no performance value.

## Firmware Change

Files changed:

- `code/hbprobe/main/cmsis_dap/DAP_config.h`
- `code/hbprobe/main/hbprobe_dap.c`
- `code/hbprobe/main/hbprobe_dedicated_io.c`

Changes:

- Removed nRESET from the dedicated GPIO bundle.  Dedicated GPIO now covers only SWCLK/SWDIO.
- `PIN_nRESET_IN()` always reads GPIO6 through the normal GPIO input register.
- `PIN_nRESET_OUT()` always drives GPIO6 through the normal GPIO output register.
- GPIO6/T_NRST is configured as `GPIO_MODE_INPUT_OUTPUT` with pull-up enabled, instead of open-drain.

Result after flashing:

- `python code\hbprobe\tools\hbprobe_bulk.py stats` succeeded.
- `python code\hbprobe\tools\hbprobe_bulk.py gpio-read --gpio 6` reported `level: 1` with reset released.

Build/flash:

- ESP-IDF build passed.
- Flash to COM23 passed and image verified.
- Existing PSRAM benchmark unused-symbol warnings remain unchanged.

## OpenOCD Driver Change

External repo:

- `G:\daplink_hs\openocd-hb`
- File: `src/jtag/drivers/hbprobe.c`

Changes:

- Added `DAP_SWJ_Pins` transport in the hbprobe adapter.
- Added adapter status logging for SWCLK/SWDIO/nRESET.
- Added `.reset` callback so OpenOCD can drive SRST through HBProbe.

Patch snapshot is saved in:

- `skill/patches/openocd_hbprobe_reset_pins.patch`

Important note: for STM32L4, `reset_config srst_only srst_nogate` was required to make OpenOCD use adapter SRST.  With the default target config, OpenOCD may prefer SYSRESETREQ and not call the adapter SRST callback.

## Validation Evidence

Post-fix reset-halt command:

```powershell
G:\daplink_hs\openocd-hb\src\openocd.exe -d2 -s G:\daplink_hs\openocd-hb\tcl `
  -f G:\daplink_hs\openocd-hb\tcl\interface\hbprobe.cfg `
  -f G:\daplink_hs\openocd-hb\tcl\target\stm32l4x.cfg `
  -c "reset_config srst_only srst_nogate" `
  -c "adapter speed 2000" `
  -c "init" -c "reset halt" -c "shutdown"
```

Log:

- `skill/openocd_l452_resetdiag_15_nreset_gpio_only_srst_reset_halt.log`

Key result:

- `HBProbe pins: ... nRESET=1`
- `SWD DPIDR 0x2ba01477`
- `[stm32l4x.cpu] Examination succeed`
- `HBProbe reset pins after srst=0 trst=1: nTRST=1 nRESET=1`
- `[stm32l4x.cpu] halted due to debug-request`

SRAM smoke command wrote and read 256 words at `0x20000000`:

- `skill/openocd_l452_resetdiag_17_nreset_gpio_only_sram_256w.log`

Key result:

- `0x20000000` through `0x200003e0` read back as `12345678`
- `HBProbe SWD summary: packets=90 transfers=901 block_packets=3`

This confirms halt/reset is stable enough for the next RAM benchmark step, and the OpenOCD hbprobe adapter is already exercising block transfer batching on this workload.

## Next Steps

1. Reuse the L452 RAM benchmark references under `code/RP2350`, especially the HSI16+PLL-to-80MHz setup and frequency sweep reports.
2. Create or adapt a Python/OpenOCD benchmark script for L452 SRAM read/write/verify using `reset_config srst_only srst_nogate`.
3. Measure baseline with the current CMSIS-DAP command path and hbprobe OpenOCD queue batching.
4. Only after the baseline is reproducible, add hbprobe vendor fast queue integration to OpenOCD.
