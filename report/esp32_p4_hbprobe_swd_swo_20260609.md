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

## Post power-cycle investigation

H750 was power-cycled and P4 firmware was rebuilt/flashed again on COM23.

- H750 programming through HBProbe succeeded once after power-cycle:
  OpenOCD detected `SWD DPIDR 0x6ba02477`, detected Cortex-M7, programmed
  `code/h750tb/build/h750tb.elf`, verified it, and reset the target.
- Later OpenOCD runs remained intermittent:
  DPIDR and AP2 examination often succeeded, but CPU/AP0 examination failed on
  SCS/CoreSight reads such as `0xe000ed00`, `0xe000ed04`, `0xe000edf0`, and
  `0xe0000e80`.
- Capture
  `capture/h750_swd/h750_swd_dap_worker_20260609_102833.dsl` shows SWCLK burst
  average about `104.7 kHz`; SWO edges on CH10 are present.
- The lightweight SWD scanner in `skill/analyze_swd_timing.py` now reports
  request/ACK candidates. It is intentionally approximate, but the captures show
  many non-OK/WAIT/FAULT ACK candidates during failing OpenOCD sessions.

## Documentation check

Sources checked:

- Arm ADIv5.0 to ADIv5.2 Architecture Specification, section B4:
  valid SWD responses are OK, WAIT, and FAULT, with ACK transmitted LSB-first.
  AP reads are posted and the final result is returned by a following AP read or
  DP `RDBUFF`. Arm also states that after protocol errors the target can enter a
  protocol error or lockout state and recovery requires line reset.
- Arm CMSIS-DAP 2.1.1 command reference:
  `DAP_Transfer` response bits encode OK/WAIT/FAULT/NO_ACK and protocol error;
  `DAP_TransferConfigure` idle cycles only adds extra clocks after transfers.
- ST RM0433 / STM32H7 debug training:
  DBGMCU is on the debug APB bus and debugger access goes through AP2. OpenOCD's
  `target/stm32h7x.cfg` matches this: it accesses DBGMCU at `0xE00E1000` via
  AP2, while CPU/SCS/CoreSight reads use the Cortex-M7/AP0 path.

Current conclusion:

- The root cause is not USB enumeration, the DAPLink v2 descriptor, or P4
  VDDPST_5 power. DPIDR is stable once the full SWJ JTAG-to-SWD sequence is sent.
- The failure is concentrated in AP0 MEM-AP / Cortex-M7 debug memory
  transactions. AP2/DBGMCU can often be reached, which agrees with ST's AP2
  debug-bus description and explains why OpenOCD may get past AP2 but fail while
  examining the CPU.
- Direct CMSIS-DAP probing confirms the same shape: after a full SWJ sequence,
  DPIDR reads as `0x6ba02477`, CTRL/STAT can reach `0xf8000040`, and AP0 IDR can
  be read, but subsequent AP transactions can still fall into `NO_ACK`.
- Forcing one idle clock after every transfer did not improve the failure and was
  reverted. Moving DAP execution out of the TinyUSB xfer callback and protecting
  SWD bitbang sections with a FreeRTOS critical section were kept as structural
  improvements for the next recovery-state implementation.

Next firmware direction:

- Add explicit protocol-error recovery in the CMSIS-DAP path: on invalid ACK,
  parity error, or `NO_ACK`, stop driving SWDIO for the possible data phase,
  issue a line reset plus JTAG-to-SWD sequence, clear DP sticky flags, power up
  debug again, then retry only safe DP/AP setup transactions.
- Add a real target nRESET pin in the HBProbe basic pin map if hardware routing
  is available. Without nRESET, OpenOCD cannot do connect-under-reset or force a
  deterministic H750 recovery after a bad AP0 transaction.

## NRST added on GPIO24

User wiring update:

- P4 GPIO24 -> H750 NRST
- LA CH11 -> H750 NRST

Firmware changes:

- `PIN_nRESET_GPIO` is now GPIO24.
- CMSIS-DAP `PIN_nRESET_IN()` / `PIN_nRESET_OUT()` are implemented.
- GPIO24 is configured as open-drain with pull-up enabled. Writing `0` asserts
  reset; writing `1` releases reset.
- `DAP_ResetTarget()` now asserts NRST for about 10 ms, releases it, then waits
  about 50 ms.
- The capture wrapper default channels now include `CH11`, and
  `skill/openocd_h750_reset_halt.py` provides a reusable reset/halt stimulus for
  CH11-triggered captures.

Verification:

- Direct CMSIS-DAP `DAP_ResetTarget` returned `0a0001`, meaning command OK and
  target reset sequence executed.
- CH11-triggered capture:
  `capture/h750_swd/h750_nrst_reset_halt_20260609_104439.dsl`
  - CH11 reset edge captured.
  - OpenOCD `init; reset halt; shutdown` succeeded.
  - CPU examination succeeded and H750 halted at `pc: 0x08005414`.
- Full OpenOCD programming with explicit reset/halt succeeded:
  `adapter speed 100; init; reset halt; program code/h750tb/build/h750tb.elf verify reset exit`
  exited `0`, programmed the image, and reported `Verified OK`.

Root-cause update:

- The main blocker was lack of deterministic H750 hardware reset. Once NRST was
  available, OpenOCD could halt the Cortex-M7 before the running test firmware or
  a previous SWD protocol error left AP0/CoreSight access unreliable.
- SWD physical/power basics are valid: DPIDR remains `0x6ba02477`, AP2
  examination succeeds, CPU examination succeeds after reset/halt.

Official DAPLink reuse / license note:

- Local DAPLink source at `G:\daplink_hs\daplink` is licensed under Apache-2.0.
  Source files such as `source\daplink\cmsis-dap\SW_DP.c` carry
  `SPDX-License-Identifier: Apache-2.0`.
- Apache-2.0 is permissive and can generally be used in closed-source products,
  provided copyright notices, license text, required notices, and modification
  notices are preserved.
- Current integration keeps the CMSIS-DAP protocol implementation aligned with
  DAPLink: `DAP.c` matches the local DAPLink copy, and `SW_DP.c` keeps the same
  SWD protocol logic. P4-specific work is isolated in `DAP_config.h`,
  `hbprobe_dap.c`, and USB/task glue in `main.c`.

## H750 SWO bring-up and P4 RX diagnosis

User-provided ST community reference:

- `https://community.st.com/t5/stm32-mcus-products/stm32h7-swo-printf-not-working/td-p/389357`

Relevant finding from that thread matches the local measurements:

- STM32H7 SWO is not configured through the usual Cortex-M `0xE0040000` TPIU
  window.
- The working H7 path uses ST-specific blocks:
  - `SWO_BASE = 0x5C003000`
  - `SWTF_BASE = 0x5C004000`
  - `DBGMCU->CR = 0x00700000`
  - unlock `SWO_LAR` and `SWTF_LAR` with `0xC5ACCE55`
  - `SWO_CODR = SystemCoreClock / swo_baud - 1`
  - `SWO_SPPR = 2` for NRZ/UART
  - set `SWTF_CTRL bit0` to enable ITM input into the SWO funnel

Firmware changes:

- H750 test firmware now configures PB3 as AF0 trace and uses the H7 SWO/SWTF
  register path above.
- H750 SWO test rate was temporarily set to `2 Mbps` for bring-up.
- H750 QSPI scan covers W25Q128 candidate mappings and prints the report through
  ITM stimulus port 0.
- `__io_putchar()` now routes libc `_write()`/`printf()` traffic to ITM port 0.
- PB3 fault blinking was removed because PB3 is the real SWO pin and the GPIO
  marker confused captures.

Verification:

- H750 build passed with `mingw32-make -j4`.
- H750 flash through HBProbe/OpenOCD passed and verified.
- OpenOCD register readback after reset/run showed:
  - `SWO_CODR = 0xEF` for `480 MHz / 2 MHz - 1`
  - `SWO_SPPR = 0x2`
  - `SWTF_CTRL = 0x303`
  - `ITM_TER = 0xFFFFFFFF`
- Manual OpenOCD ITM stimulus through `skill/h750_manual_swo_itm.cfg` produced
  `48420` CH10 edges in
  `capture/h750_swd/h750_manual_itm_mww_2m_20260609_113914.dsl`.
- H750 firmware reset/run produced `93380` CH10 edges in
  `capture/h750_swd/h750_firmware_swo_openocd_run_2m_20260609_114129.dsl`.
- `sigrok-cli` decoded the CH10 capture as `2 Mbps` UART bytes, proving the
  H750 SWO physical waveform and baudrate are valid.

P4 RX diagnosis:

- Standard UART RX expects idle high and a falling start bit. If SWO is truly
  idle-low during data gaps, P4 UART RX can frame incorrectly or report break.
- P4 firmware was flashed with a temporary RX inversion experiment; it still
  reported `DAP_SWO_Status` buffered count `0`.
- A GPIO53 debug counter was added to P4 SWO extended status:
  `DAP_SWO_ExtendedStatus` request bit `0x80` returns current GPIO53 level and
  a GPIO any-edge ISR count.
- During H750 SWO output, P4 reported GPIO53 level `0` and edge count `0`.

Current conclusion:

- H750 SWO generation is now working.
- The current blocker is not just UART polarity. P4 GPIO53 is not seeing the
  CH10 SWO waveform at all.
- Next hardware/software check should confirm the probe point: LA CH10 must be
  clipped at the P4 GPIO53 pad/net, not only at the H750 PB3/SWO side. If it is
  already at the P4 pad, investigate ESP32-P4 GPIO53 pad domain, board routing,
  or whether another function is holding that pad low.

## 4800 baud GPIO-level validation

User confirmed the SWO/P4 GPIO53 connection is correct and requested a very low
speed test with P4-side GPIO sampling.

Important SWO divider finding:

- STM32H7 `SWO_CODR` uses only the low 13 bits. With the current `480 MHz`
  trace clock, true CoreSight SWO cannot be set to `4800 baud`.
- Writing `SystemCoreClock / 4800 - 1 = 99999` read back as `0x69f`, confirming
  truncation. The lowest true SWO baud at 480 MHz is about `58.6 kbaud`.
- To get true CoreSight SWO at `4800`, H750 trace/core clock must be reduced to
  roughly `39 MHz` or less. For physical-path validation, a temporary PB3 GPIO
  4800 baud bitbang test was used instead.

Temporary test firmware:

- `HBTEST_PB3_GPIO_UART_4800_TEST` in `code/h750tb/Core/Src/main.c` drives PB3
  as a GPIO output and repeatedly sends `HBSWO4800\r\n` as 4800 baud 8N1.
- This is not CoreSight SWO; it is a line/pad validation mode on the same
  H750 PB3 / P4 GPIO53 physical net.

P4-side result:

- P4 firmware was flashed with GPIO53 diagnostic sampling and UART RX inversion
  disabled.
- During the 4800 baud PB3 bitbang test, `DAP_SWO_ExtendedStatus(0x83)` showed
  GPIO53 edge counts increasing, e.g. from `0x01e5` through `0x0f2c`.
- `DAP_SWO_Data` returned repeated ASCII:
  `HBSWO4800\r\n`.

Conclusion update:

- The P4 GPIO53 pad and UART input path are valid at low speed.
- The earlier zero-count result at 2 Mbps was not caused by a wrong physical
  connection. It is more likely related to the real CoreSight SWO stream
  properties: speed, idle polarity/break behavior, ITM packet framing, or P4
  UART/ISR handling at high rate.
- Next recommended test is true CoreSight SWO at the lowest possible H750
  divider (`CODR=8191`, about `58.6 kbaud`) with P4 UART non-inverted first,
  then inverted only if LA confirms physical idle-low.

## Arm SWO definition notes

Sources checked:

- Arm CoreSight TPIU-M Technical Reference Manual, document
  `102427_0001_02_en`, section `3.4-3.6`.
- Arm CMSIS-DAP SWO command reference.

Arm TPIU-M definition:

- TPIU-M supports three trace output modes selected by `TPIU_SPPR.TXMODE`:
  parallel trace, SWO UART/NRZ, and SWO Manchester.
- `TPIU_SPPR.TXMODE = 0b10` selects asynchronous SWO using NRZ encoding.
- In UART/NRZ SWO mode, `swo` can change at the symbol rate. Gross bit rate is
  one bit per symbol.
- UART/NRZ SWO carries 8 data bits with a start bit and stop bit overhead, and
  data is sent LSB first.
- The Arm timing diagram shows the UART/NRZ line in idle state, then start bit,
  `d[0]` through `d[7]`, stop bit, and idle again. The shown idle/stop level is
  high and the start bit is low, matching standard non-inverted UART receive.
- `TPIU_ACPR.SWOSCALER` is a 13-bit prescaler. Symbol rate is:
  `traceclkin / (SWOSCALER + 1)`.

Implications for HBProbe:

- P4 UART RX should be configured as normal non-inverted UART for Arm SWO
  UART/NRZ unless the board or target adds inversion externally.
- A P4 RX pull-up can bias an undriven/tri-stated line high, but it cannot
  override an actively driven low SWO output.
- If H750 SWO appears idle-low on the analyzer, that is not the expected
  UART/NRZ idle state from the Arm timing diagram. Likely causes to check are
  target pin mode not yet switched to SWO, SWO block disabled/clock-gated,
  low-power/debug clock state, external loading, or the analyzer trigger window
  catching a disabled/held state rather than active NRZ SWO idle.

## SWO rate sweep and QSPI pin scan update

Date: 2026-06-09

Firmware and scripts changed:

- `code/h750tb/Core/Src/main.c`
  - H750 PB3 is configured as AF0 TRACE with pull-up.
  - H750 SWO output is mirrored to USART1 so QSPI scan text can still be
    collected through P4 CDC while the SWO receive path is under debug.
  - QSPI scan now records JEDEC ID, status registers `SR1/SR2`, and a 16-byte
    `0x6B` quad-output read sample from address `0`.
- `skill/swo_rate_sweep.py`
  - Uses OpenOCD to set H750 `SWO_CODR` for each baudrate, then reads P4
    CMSIS-DAP `DAP_SWO_Data`.
- `skill/read_h750_qspi_uart.py`
  - Drains stale P4 CDC/UART data, resets H750 through OpenOCD, and stores a
    filtered QSCAN text report plus raw capture bytes.

Build and flash:

- H750 build passed: `mingw32-make -j4`.
- H750 flash/verify through HBProbe CMSIS-DAP/OpenOCD passed.

SWO stable-rate result through the current P4 `DAP_SWO_Data` path:

| H750 actual baud | Prescaler | Duration | P4 bytes read | Result |
| ---: | ---: | ---: | ---: | --- |
| 58,600.9 | 8190 | 3 s | 0 | FAIL |
| 115,218.4 | 4165 | 3 s | 0 | FAIL |
| 500,000 | 959 | 3 s | 0 | FAIL |
| 1,000,000 | 479 | 3 s | 0 | FAIL |
| 2,000,000 | 239 | 3 s | 0 | FAIL |
| 5,000,000 | 95 | 3 s | 0 | FAIL |

Current SWO conclusion:

- No true CoreSight SWO baudrate is stable through P4 `DAP_SWO_Data` yet.
- The known-good 4800 baud test was a GPIO 8N1 bitbang validation on the same
  PB3/GPIO53 net, not true CoreSight SWO.
- True CoreSight SWO cannot be set to 4800 baud with H750 running at 480 MHz
  because `SWO_CODR/SWOSCALER` is 13-bit. The lowest achievable true SWO rate
  at this clock is about 58.6 kbaud.
- Previous LA captures proved H750 can generate SWO waveforms, so the current
  product blocker remains the P4 SWO receive path or the exact signal seen at
  P4 GPIO53 during real CoreSight SWO.

QSPI scan result:

- Device: board-marked W25Q128, JEDEC ID `EF4018`.
- Confirmed pins:
  - `CLK = PB2`
  - `NCS = PB6`
  - `IO0 = PD11`
  - `IO1 = PD12`
  - `IO2 = PE2`
  - `IO3 = PD13`

Evidence:

- Candidate `BK1_PB6_PD11_PD12_PD13`:
  - `id=EF4018`, `sr1=00`, `sr2=02`
  - `0x6B` quad-output sample:
    `33372E342E302E323800E078E078E078`
  - The sample starts with ASCII-like bytes: `37.4.0.28`.
- Candidate `BK1_PB6_PD11_PD12_PA1`:
  - Also returns `id=EF4018`, because JEDEC ID is a single-line command and
    does not exercise IO3.
  - `0x6B` quad-output sample:
    `BBBFAEBCAEB8AEBAB888E8F8E8F8E8F8`
  - This is consistent with bit corruption from using the wrong IO3 pin.

Stored test artifacts:

- `skill/swo_rate_sweep_results.json`
- `skill/h750_qspi_scan_uart1_quad.txt`

## CDC display name and SWO root-cause update

Date: 2026-06-09

CDC display name:

- Compared Windows PnP fields for COM23 and HBProbe COM26.
- COM23:
  - Service: `silabser`
  - `DEVPKEY_Device_FriendlyName = Silicon Labs CP210x USB to UART Bridge (COM23)`
  - `DEVPKEY_Device_DeviceDesc = Silicon Labs CP210x USB to UART Bridge`
  - `DEVPKEY_Device_BusReportedDeviceDesc = CP2102N USB to UART Bridge Controller`
- HBProbe COM26:
  - Service: `usbser`
  - `DEVPKEY_Device_FriendlyName = USB Serial Device / USB 串行设备 (COM26)`
  - `DEVPKEY_Device_DeviceDesc = USB Serial Device`
  - `DEVPKEY_Device_BusReportedDeviceDesc = HB Probe Basic CDC`
- Conclusion: the firmware descriptor/interface string is already reaching
  Windows as `BusReportedDeviceDesc`. Device Manager's Ports display name is
  coming from the bound driver/INF `DeviceDesc/FriendlyName`, not directly from
  the USB string descriptor.
- Added:
  - `skill/set_hbprobe_cdc_friendly_name.ps1`: local administrator override
    for the current present HBProbe CDC instance.
  - `skill/hbprobe_basic_cdc_usbser.inf`: production INF template that still
    uses inbox `usbser.sys` but supplies `HB Probe Basic CDC` as DeviceDesc.
    A real release package must be signed.

SWO P4-side diagnosis:

- Added UART event/error counters and RMT RX edge-duration diagnostics to
  `code/hbprobe/main/hbprobe_swo.c`.
- P4 UART configuration was verified by readback:
  - requested and actual baud match at `58.594 kbaud`, `2 Mbps`, and `5 Mbps`
  - 8N1, non-inverted RX remains the correct setting for Arm SWO UART/NRZ
  - no UART FIFO overflow, frame error, or parity error was observed when valid
    manual ITM data was present
- P4 RMT RX was added as a diagnostic path. It is not yet used as the production
  `SWO_Data` backend, but it confirms whether GPIO53 sees edge-duration symbols.

Important SWO root cause:

- The previous sweep started OpenOCD, configured H750 SWO registers, let OpenOCD
  exit, then enabled/read P4 `SWO_Data`.
- In that state P4 saw:
  - UART actual baud correct
  - `gpio_edges = 0`
  - `rmt_symbol_count = 0`
  - `SWO_Data bytes = 0`
- When P4 SWO capture is enabled first, then OpenOCD remains active for
  `reset run`, H750 firmware SWO is received.
- Therefore the earlier "P4 UART broken" hypothesis is rejected. The failure was
  the test method and/or target trace state after the debug session closed.

Validated active-debug SWO result:

- Stimulus: `skill/run_h750_reset_run_5s.cmd`
- P4 baud: `58,594`
- Result file: `skill/swo_firmware_reset_run_diag_result.json`
- Received bytes: `755`
- GPIO53 edges: `2159`
- UART actual baud: `58594`
- UART overflow/frame/parity errors: `0`
- RMT symbols: `299`

Manual ITM cross-check:

- Stimulus: `skill/run_h750_manual_swo_itm.cmd`
- P4 baud: `2 Mbps`
- Result file: `skill/swo_manual_stimulus_diag_result.json`
- Received bytes: `10490`
- GPIO53 edges: `4471`
- UART overflow/frame/parity errors: `0`

Next SWO work:

- Rewrite the rate sweep so P4 capture starts before the OpenOCD debug session
  and OpenOCD remains active during target SWO generation.
- For high-rate firmware testing, configure H750 SWO baud before firmware emits
  trace, or flush the P4 UART buffer after changing H750 `SWO_CODR`; otherwise
  early `58.6 kbaud` bytes decoded at `2 Mbps` produce `0x00`/break artifacts.
