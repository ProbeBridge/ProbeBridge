# OpenOCD H750 QSPI Pin Check

Date: 2026-06-11

## Question

Check whether the OpenOCD source installed at `G:\daplink_hs\openocd-lf`
uses a QSPI pin definition that differs from the attached H750 board.

## Result

Yes. The OpenOCD stock H750 Discovery board script uses a different QSPI
pinout and flash topology from this board.

Stock OpenOCD path:

- `G:\daplink_hs\openocd-lf\install\share\openocd\scripts\board\stm32h750b-disco.cfg`
- It sources `board/stm32h7x_dual_qspi.cfg`.

Stock `stm32h7x_dual_qspi.cfg` pinout:

- `BK1_NCS = PG06`
- `CLK = PF10`
- `BK1_IO0 = PD11`
- `BK1_IO1 = PF09`
- `BK1_IO2 = PF07`
- `BK1_IO3 = PF06`
- `BK2_IO0 = PH02`
- `BK2_IO1 = PH03`
- `BK2_IO2 = PG09`
- `BK2_IO3 = PG14`

It also configures dual-flash mode for two MT25QL512-like devices:

- `QUADSPI_CR = 0x05500058`
- `QUADSPI_DCR = 0x001A0200`
- `DFM = 1`

Our board's confirmed W25Q128 pinout is:

- `CLK = PB2`
- `NCS = PB6`
- `IO0 = PD11`
- `IO1 = PD12`
- `IO2 = PE2`
- `IO3 = PD13`

The local project config `skill/h750_qspi_openocd.cfg` already uses this
confirmed single-bank pinout and does not use the stock dual-QSPI pinout.

## Important Distinction

The current OpenOCD failure:

```text
Error: No QSPI, no OCTOSPI at 0x52005000
```

is not direct evidence of a pin mismatch. This error is emitted inside
`src/flash/nor/stmqspi.c::stmqspi_probe()` before an external flash command
or JEDEC ID read is attempted.

The driver first probes the STM32 QSPI/OCTOSPI controller by writing a magic
value to `QSPI_ABR` at `io_base + 0x1c`. If that readback fails, it then checks
the OCTOSPI magic register. Only after this controller-detection step succeeds
does the driver continue to external flash detection.

Manual SWD register access has shown that the H750 QUADSPI register block at
`0x52005000` is present and writable:

- `RCC_AHB3ENR` can enable the QSPI clock bit.
- `QSPI_CR` and `QSPI_DCR` read as zero after reset.
- Writing `QSPI_CR.EN` sticks.

Therefore the next likely fix is not another QSPI pin change. The next step is
to debug or patch OpenOCD's `stmqspi_probe()` controller detection for this
H750 state, then continue using `stmqspi` for the W25Q128 flash.

## Recommended Next Step

1. Directly test `QSPI_ABR` readback with clock enabled and with/without
   `QSPI_CR.EN`.
2. If `QSPI_ABR` remains unsuitable as a presence test on this H750 setup,
   patch `stmqspi_probe()` to accept the STM32H7 QUADSPI controller when
   `0x52005000` CR/DCR/SR/CCR accesses succeed.
3. Keep `skill/h750_qspi_openocd.cfg` as the board-specific pin
   initialization, because its pinout matches the verified W25Q128 wiring.

## Fix Applied

Two independent problems were found.

1. `skill/h750_qspi_openocd.cfg` had an incorrect `GPIOD_AFRH` mask/value for
   `PD11/PD12/PD13`. The old value configured `PD12/PD13/PD14`; `PD11`
   remained out of QUADSPI AF mode, so `IO0` was not connected to the QSPI
   controller.
2. `G:\daplink_hs\openocd-lf\src\flash\nor\stmqspi.c` allocated
   `stmqspi_flash_bank` with `malloc()` and did not clear it. The `octo` flag
   can then be non-zero before probe has identified the controller. In that
   state, `stmqspi_probe()` may read `io_base + OCTOSPI_SR`, which is
   `0x52005020` for this bank and maps to `QSPI_DR` on STM32H750. That causes
   a stalled AP access.

Applied changes:

- Changed OpenOCD `stmqspi_flash_bank_command()` allocation from `malloc()` to
  `calloc()`, then rebuilt and installed OpenOCD under
  `G:\daplink_hs\openocd-lf\install`.
- Corrected the `PD11/PD12/PD13` AFRH fields in
  `skill/h750_qspi_openocd.cfg`.
- Added QSPI reset/release, D1HCLK source selection, QSPI flag clearing, and
  pull-ups for `NCS/IO1/IO2/IO3`.
- Changed the reset-init QSPI setup to leave a valid 1-1-1 memory-mapped READ
  template in `CCR`:

```tcl
h750_qspi_init 0x17 9 1 0
```

## Verification

Raw QUADSPI JEDEC read using `0x9f` returned:

```text
JEDEC_WORD=0x001840EF
```

This corresponds to W25Q128 JEDEC ID `EF 40 18`.

Final OpenOCD validation command:

```powershell
G:\daplink_hs\openocd-lf\install\bin\openocd.exe `
  -s G:\daplink_hs\openocd-lf\install\share\openocd\scripts `
  -f skill/h750_qspi_openocd.cfg `
  -c "adapter speed 1000; init; reset init; flash probe 1; shutdown"
```

Result:

```text
Info : flash1 'win w25q128fv/jv' id = 0x1840ef size = 16384 KiB
```

The external QSPI flash is now detected by OpenOCD's existing `stmqspi`
driver with the board-specific pin initialization.
