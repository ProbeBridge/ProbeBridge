# HBProbe Workspace Rules

## Git Synchronization Rule

- After finishing a task, keep writing reports and committing important local
  changes to the relevant repository as before.
- Do not push merely because a task completed.
- From 2026-06-20 onward, if any local working branch is ahead of its upstream
  by 10 or more commits, push that branch once after the current safe commit
  point.
- Before pushing, confirm the worktree has no unintended staged/uncommitted
  changes and do not include unrelated dirty files.
- This threshold rule applies to the active repositories used in this workspace,
  including `ProbeBridge`, `HBView`, `hbprobe`, and related local forks.

# HBProbe Flash and USB HS Stress Scripts

Workspace-level helper scripts for the ESP32-P4 project in `code/hbprobe`.

## Environment

- ESP-IDF: `G:\esp32-s3\esp-idf`
- Default flash port: `COM23`
- USB device: `0D28:0205`
- HB probe basic USB profile:
  - `MI_00/MI_01`: CDC ACM, USB string `HB Probe Basic CDC`
  - `MI_02`: WinUSB `HB Probe Basic CMSIS-DAP v2`
- Basic benchmark endpoints:
  - DAP OUT/IN: `0x01`, `0x81`
  - CDC OUT/IN: `0x04`, `0x84`
- Logic analyzer GPIO trace:
  - `CH5` / GPIO5: IN submit pulse
  - `CH6` / GPIO6: IN transfer-complete callback pulse
  - `CH7` / GPIO7: endpoint claim/xfer failure pulse

Install Python dependencies:

```powershell
python -m pip install -r .\code\hbprobe\tools\requirements.txt
python -m pip install libusb1
```

## Flash

```powershell
python .\skill\flash_hbprobe.py -p COM23
```

## CDC COM Name

The firmware exposes the product string `HB Probe Basic` and the CDC interface
string `HB Probe Basic CDC`. Windows reports that string as
`DEVPKEY_Device_BusReportedDeviceDesc`, but Device Manager's Ports display name
uses `DEVPKEY_Device_FriendlyName/DEVPKEY_NAME` from the bound driver/INF. With
the inbox `usbser.sys` driver this remains `USB Serial Device (COMx)` unless a
driver package or local FriendlyName override is installed.

For a local development machine, run an elevated PowerShell and use:

```powershell
powershell -ExecutionPolicy Bypass -File .\skill\set_hbprobe_cdc_friendly_name.ps1
```

This changes the current Windows device instance to a name like
`HB Probe Basic CDC (COM26)`. It is a local display-name override, not a USB
descriptor requirement and not a replacement for an optional production INF.

For a production-style package that still uses inbox `usbser.sys`, start from
`skill\hbprobe_basic_cdc_usbser.inf` and sign the package.

## Stress Test

Run the product target suite:

```powershell
python .\skill\stress_hbprobe.py --product-targets -t 10 -r 3 --timeout-ms 5000 --async-depth 8
python .\skill\evaluate_hbprobe_targets.py
```

Product targets are defined in:

```text
skill/hbprobe_benchmark_targets.json
```

Run the standard test set:

```powershell
python .\skill\stress_hbprobe.py -t 10 -r 3 --skip-echo
```

Run DAP, Bridge, and LA tests:

```powershell
python .\skill\stress_hbprobe.py -t 10 -r 3 --skip-echo --bridge-in --la-in --all-in --async-depth 8
```

Results are written to:

```text
skill/hbprobe_stress_results.json
```

Direct one-off commands:

```powershell
python .\code\hbprobe\tools\hbprobe_bulk.py in -t 10 -s 1048576 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py bridgeout -t 10 -s 262144 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py bridgeout1 -t 10 -s 262144
python .\code\hbprobe\tools\hbprobe_bulk.py bridgein -t 10 -s 262144 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py bridgein1 -t 10 -s 262144 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py lain -t 10 -s 262144 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py allin -t 10 -s 262144 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py out -t 10 -s 1048576
python .\code\hbprobe\tools\hbprobe_bulk.py stats
```

Validate that three Windows processes can open the three WinUSB interfaces at
the same time:

```powershell
python .\skill\open_hbprobe_winusb_interfaces.py --seconds 3
```

The high-speed benchmark script uses libusb, which opens the composite device
by VID/PID and is not the correct Windows API for proving three-process
multi-interface access. Product applications should open their interface path
by the `DeviceInterfaceGUIDs` assigned to `MI_02`, `MI_03`, or `MI_04`.

Sweep IN benchmark parameters:

```powershell
python .\skill\sweep_hbprobe_in.py --seconds 2
```

The current best host chunk size is usually `262144` bytes.

## GPIO Logic Analyzer Capture

Capture CH5/CH6/CH7 and automatically start a short triple-IN benchmark after
the Kingst LA5016 is armed:

```powershell
python .\skill\capture_hbprobe_gpio.py --bench lain --bench-seconds 1 --samplerate 100MHz --samples 5000000
```

The default trigger is `CH5=r`. Captures are written under:

```text
capture/hbprobe_gpio
```

Convert sigrok captures to DSView format before review:

```powershell
python .\skill\sr_to_dsview_fast.py <input.sr> -o <output.dsl> --force
```

Use the converted DSView file for waveform inspection.
# HBProbe DAP/CDC/SWO Benchmarks

Use `benchmark_dap_cdc_swo.py` for the DAPLink v2, EP0, CDC ACM, and SWO
checks added for the ESP32-P4 + STM32H750 test setup.

Examples:

```powershell
python .\skill\benchmark_dap_cdc_swo.py dap-info
python .\skill\benchmark_dap_cdc_swo.py ep0 -t 3
python .\skill\benchmark_dap_cdc_swo.py cdc-rx --port COM26 -t 3
python .\skill\benchmark_dap_cdc_swo.py cdc-tx --port COM26 -t 3
python .\skill\benchmark_dap_cdc_swo.py cdc-bidir --port COM26 -t 3
python .\skill\benchmark_dap_cdc_swo.py swo --swo-baud 5000000 -t 3
python .\skill\benchmark_dap_cdc_swo.py cdc-usb-rx --port COM26 -t 3
python .\skill\benchmark_dap_cdc_swo.py cdc-usb-tx --port COM26 -t 3
python .\skill\benchmark_dap_cdc_swo.py swo-usb -t 3
```

Signal mapping for this setup:

- SWDIO: P4 GPIO47, LA CH8
- SWCLK: P4 GPIO48, LA CH9
- SWO: P4 GPIO53, LA CH10
- H750 USART1 TX to P4 GPIO26
- H750 USART1 RX to P4 GPIO33

On the official ESP32-P4 Function EV Board v1.4 schematic, GPIO47/48/53 are
`CNN_GPIO47/48/53` and do not conflict with the on-board Ethernet PHY. The PHY
uses RMII/control nets on GPIO28/29/30/31/34/35/49/50/51/52.

GPIO47/48 are in the ESP32-P4 `VDDPST_5` pad domain, powered from
`ESP_LDO_VO4` on the Function EV Board. On the current board this rail is
`1.8V`, so SWDIO/SWCLK captures must use 1.8V logic mode or about a `0.9V`
threshold. GPIO53/SWO is on a different pad domain and was visible with the
previous 3.3V analyzer setting.

The H750 test firmware in `code/h750tb` emits deterministic USART1 and ITM SWO
patterns for throughput tests. The real CDC UART bridge and SWO UART capture
paths are configured for the P4 UART limit of `5 Mbps`, about `0.5 MB/s` of
8N1 payload. The `cdc-usb-*` and `swo-usb` modes bypass the target UART path
and measure the USB transport ceiling for HB probe basic. CDC speed is reported
in decimal `MB/s`.

## SWD waveform capture

Use the long-window capture wrapper when OpenOCD is the stimulus, so the logic
analyzer does not stop before OpenOCD starts issuing SWD transactions:

```powershell
python .\skill\capture_h750_swd.py --name h750_openocd_swd `
  --samplerate 100MHz --samples 10000000 --capture-timeout 30 `
  --threshold 0.9-0.9 --channels CH8,CH9,CH10,CH11 --trigger CH9=r --openocd
```

GPIO24 drives H750 NRST and is connected to LA CH11. Use `--trigger CH11=f`
when the capture must be aligned to target reset assertion.

For minimal pin-path testing, temporarily set `HBPROBE_PIN_TOGGLE_TEST` to `1`
in `code\hbprobe\main\main.c`, flash on `COM23`, and capture without a trigger:

```powershell
python .\skill\capture_h750_swd.py --name min_pin_toggle_mirror_5_10 `
  --samplerate 20MHz --duration-sec 0.2 --capture-timeout 10 `
  --threshold 0.9-0.9 --channels CH5,CH6,CH7,CH8,CH9,CH10 `
  --no-trigger --no-stimulus
```

The wrapper writes both `.sr` and DSView `.dsl` files under
`capture\h750_swd`.

## H750 SWO rate and QSPI scan

Sweep true CoreSight SWO rates through the P4 CMSIS-DAP `SWO_Data` path:

```powershell
$openocd='C:\Users\dev\AppData\Local\Microsoft\WinGet\Packages\xpack-dev-tools.openocd-xpack_Microsoft.Winget.Source_8wekyb3d8bbwe\xpack-openocd-0.12.0-7\bin\openocd.exe'
$scripts='C:\Users\dev\AppData\Local\Microsoft\WinGet\Packages\xpack-dev-tools.openocd-xpack_Microsoft.Winget.Source_8wekyb3d8bbwe\xpack-openocd-0.12.0-7\openocd\scripts'
python .\skill\swo_rate_sweep.py --openocd $openocd --openocd-scripts $scripts `
  --rates 58594,115200,500000,1000000,2000000,5000000 -t 3
```

Read the H750 W25Q128 QSPI candidate scan through the P4 CDC UART bridge:

```powershell
python .\skill\read_h750_qspi_uart.py --openocd $openocd `
  --openocd-scripts $scripts --out skill\h750_qspi_scan_uart1_quad.txt
```

The QSPI scan prints JEDEC ID, status registers, and a quad-output read sample.
Single-line JEDEC ID cannot distinguish IO3; use the quad sample to choose the
real IO3 pin.

Diagnose real target SWO while an OpenOCD debug session remains active:

```powershell
python .\skill\swo_manual_stimulus_diag.py --baud 58594 `
  --stimulus skill\run_h750_reset_run_5s.cmd `
  --out skill\swo_firmware_reset_run_diag_result.json
```

Cross-check the P4 UART/RMT receive path with manual ITM writes:

```powershell
python .\skill\swo_manual_stimulus_diag.py --baud 2000000 `
  --stimulus skill\run_h750_manual_swo_itm.cmd
```
