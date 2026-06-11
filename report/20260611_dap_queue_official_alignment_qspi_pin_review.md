# DAP Queue Official Alignment and H750 QSPI Pin Review

Date: 2026-06-11

## Scope

- Align the ESP32-P4 HBProbe CMSIS-DAP queue behavior with the official DAPLink v2 implementation in `G:\daplink_hs\daplink`.
- Preserve the currently working Keil internal-flash programming path for the STM32H750 target.
- Re-check the earlier H750 W25Q128 QSPI pin-scan evidence and explain why the historical result looked ambiguous.

## DAP Queue Change

Reference implementation:

- `G:\daplink_hs\daplink\source\daplink\cmsis-dap\DAP_queue.c`

Key official behavior:

- `DAP_queue_execute_buf()` calls `DAP_ExecuteCommand()`, not `DAP_ProcessCommand()`.
- This is required because the probe advertises CMSIS-DAP atomic command support. Hosts such as OpenOCD may send `ID_DAP_ExecuteCommands` packets.

Local HBProbe changes:

- `code/hbprobe/main/cmsis_dap/DAP_queue.c`
  - Switched command execution to `DAP_ExecuteCommand(reqbuf, response_buf)`.
  - Kept the request and response buffers separate, matching official DAPLink behavior.
- `code/hbprobe/main/cmsis_dap/DAP_queue.h`
- `code/hbprobe/main/main.c`
  - Kept TinyUSB response buffer ownership explicit: peek response, submit USB IN, then release the queue slot only after IN completion.
  - This differs from the official queue helper because TinyUSB `usbd_edpt_xfer()` is asynchronous in this firmware.

Rationale:

- The official DAPLink queue can release a send buffer at `get_send_buf()` because its USB integration owns the transfer lifetime differently.
- In this ESP-IDF/TinyUSB implementation, releasing before the IN completion risks overwriting an in-flight response under heavy flash-loader traffic.

## Build and Flash

ESP32-P4 HBProbe build:

- Command: `idf.py build`
- Result: pass
- Image: `code/hbprobe/build/hbprobe.bin`
- Size: `0x957e0` bytes

ESP32-P4 flash:

- Command: `idf.py -p COM23 flash`
- Result: pass
- USB enumeration after reset:
  - `USB\VID_0D28&PID_0205`
  - CDC ACM: `COM26`
  - CMSIS-DAP v2 interface present

## H750 Internal Flash Verification

Command:

```powershell
openocd -s <xpack-openocd-scripts> -f interface/cmsis-dap.cfg `
  -c "cmsis-dap backend usb_bulk; transport select swd" `
  -f target/stm32h7x.cfg `
  -c "adapter speed 1000; program G:/agent_test_project/daplinkv2_hw/code/h750tb/build/h750tb.elf verify reset exit"
```

Result:

- CMSIS-DAP v2 detected with atomic commands supported.
- STM32H750 attached over SWD.
- Internal flash programming finished.
- Verify finished with `** Verified OK **`.
- No CMSIS-DAP command mismatch occurred after the official-aligned queue fix.

This confirms the current P4 DAPLink implementation can program the H750 internal flash through OpenOCD. The user also confirmed Keil can program the H750 internal flash with the current P4 DAPLink firmware.

## QSPI Pin Review

Historical artifacts reviewed:

- `report/esp32_p4_hbprobe_swd_swo_20260609.md`
- `skill/h750_qspi_scan_uart1_quad.txt`
- `report/h750_flash_loader_benchmark_20260609.md`
- `code/h750tb/Core/Src/main.c`

Confirmed W25Q128 pins from the previous scan:

- `CLK = PB2`
- `NCS = PB6`
- `IO0 = PD11`
- `IO1 = PD12`
- `IO2 = PE2`
- `IO3 = PD13`

Why the old report looked ambiguous:

- Candidate `BK1_PB6_PD11_PD12_PD13` returned JEDEC ID `EF4018` and a plausible quad-output sample:
  - `33372E342E302E323800E078E078E078`
- Candidate `BK1_PB6_PD11_PD12_PA1` also returned JEDEC ID `EF4018`, but its quad-output sample was corrupted:
  - `BBBFAEBCAEB8AEBAB888E8F8E8F8E8F8`
- The `MATCH` marker in the scanner only checked JEDEC ID. JEDEC ID uses a 1-1-1 command and does not validate IO3.
- Therefore the PA1 candidate is a false positive for full quad operation; PD13 is the correct IO3.

Additional source-code note:

- `code/h750tb/Core/Src/main.c` scans the above candidate set and intentionally overrides Cube-generated QSPI pin setup with `HBTest_QSPI_ApplyPins()`.
- Cube-generated MSP still contains stale/default QSPI pin choices, so it should not be used as final board wiring evidence.

## Current Re-scan Note

An attempted rerun through `skill/read_h750_qspi_uart.py` produced non-text data instead of `QSCAN` output.

Reason:

- The current HBProbe basic pin map restores the P4 CDC target UART to GPIO3/GPIO4.
- The H750 USART1 physical wiring from earlier testing used P4 GPIO26/GPIO33.
- Therefore the old CDC UART readout path is no longer connected under the restored DAPLink pin map.

The failed CDC text rerun does not contradict the historical QSPI pin result. To re-run the scan with the current basic pin map, either temporarily restore the UART bridge pins to the H750 wiring or modify the H750 test firmware to store scan results in RAM and read them through SWD.

## External Keil FLM Status

External files under `G:\agent_test_project\h750tb_keil` were inspected and adjusted during the investigation:

- Added the internal flash algorithm alongside the custom W25Q128 FLM in the Keil project options.
- Increased flash algorithm RAM size.
- Rebuilt the custom W25Q128 FLM after fixing the QSPI flash-size register value and page-program length handling.

Those files are outside this repository and are not included in this git commit.
