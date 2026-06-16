# STM32H750 25 MHz HSE 480 MHz Clock Correction

Date: 2026-06-16

## Correction

The target board crystal is 25 MHz, not 24 MHz. The previous 24 MHz correction is superseded by this report.

Keeping the previous `HSE=24 MHz, PLLN=200` firmware on a 25 MHz board would make PLL1P:

```text
25 / 5 * 200 / 2 = 500 MHz
```

That is not the intended 480 MHz operating point.

## Code Changes

- Restored `HSE_VALUE=25000000` in:
  - `code/h750tb/Core/Inc/stm32h7xx_hal_conf.h`
  - `code/h750tb/Core/Src/system_stm32h7xx.c`
- Restored PLL1 in `code/h750tb/Core/Src/main.c`:
  - `M=5`
  - `N=192`
  - `P=2`
  - `Q=15`
  - `R=2`
- Restored `code/h750tb/h750tb.ioc`:
  - `RCC.HSE_VALUE=25000000`
  - `RCC.DIVN1=192`
  - `RCC.VCOInput1Freq_Value=5000000`
- Updated `skill/check_h750_clock_openocd.py` default `--hse-hz` to 25 MHz.
- Added a superseded note to `report/20260616_h750_24mhz_hse_480mhz_clock.md`.

## Clock Math

With the corrected 25 MHz crystal:

```text
VCO input  = 25 MHz / 5 = 5 MHz
VCO output = 5 MHz * 192 = 960 MHz
PLL1P      = 960 MHz / 2 = 480 MHz
PLL1Q      = 960 MHz / 15 = 64 MHz
PLL1R      = 960 MHz / 2 = 480 MHz
SYSCLK     = PLL1P = 480 MHz
HCLK       = 240 MHz because AHB prescaler is DIV2
```

## Build and Flash

Build command:

```text
C:\msys64\usr\bin\make.exe -C code/h750tb -j4
```

Build result:

```text
text=27948 data=20 bss=6292 dec=34260
```

Flash log:

- `skill/captures/h750_flash_25mhz_clockfix_20260616_152756.log`
- OpenOCD reported `Programming Finished` and `Verified OK`.

## Register Evidence

OpenOCD 1 MHz adapter:

- JSON: `skill/captures/h750_clock_check_20260616_152822.json`
- Log: `skill/captures/h750_clock_check_20260616_152822.log`
- Result:
  - `pc=0x08000b72`
  - `msp=0x2001ffe8`
  - `SYSCLK source = PLL1`
  - `PLL1 source = HSE`
  - `M=5, N=192, P=2, Q=15, R=2`
  - `VCO input = 5 MHz`
  - `VCO output = 960 MHz`
  - `PLL1P = 480 MHz`
  - `PLL1Q = 64 MHz`
  - `PLL1R = 480 MHz`
  - `SYSCLK = 480 MHz`
  - `D1 core = 480 MHz`
  - `HCLK = 240 MHz`
  - `FLASH latency = 4 WS`
  - `PWR VOS ready = true`

OpenOCD 40 MHz adapter:

- JSON: `skill/captures/h750_clock_check_20260616_152824.json`
- Log: `skill/captures/h750_clock_check_20260616_152824.log`
- Result:
  - Same decoded clock values as the 1 MHz check.
  - Register reads completed at requested 40 MHz adapter speed.

## Conclusion

The H750 target firmware is now back to the correct 25 MHz HSE configuration and is verified to initialize the core clock to 480 MHz.

This matches the original CubeMX clock plan and avoids the accidental 500 MHz overclock caused by applying the 24 MHz correction to a 25 MHz board.
