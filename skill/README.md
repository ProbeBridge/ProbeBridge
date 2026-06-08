# HBProbe Flash and USB HS Stress Scripts

Workspace-level helper scripts for the ESP32-P4 project in `code/hbprobe`.

## Environment

- ESP-IDF: `G:\esp32-s3\esp-idf`
- Default flash port: `COM23`
- USB device: `0D28:0205`
- WinUSB interfaces:
  - `MI_02`: `CMSIS-DAP v2`
  - `MI_03`: `HBProbe Bridge`
  - `MI_04`: `HBProbe Logic Analyzer`
- Benchmark endpoints:
  - DAP OUT/IN: `0x01`, `0x81`
  - Bridge OUT/IN: `0x02`, `0x07`, `0x82`, `0x87`
  - LA OUT/IN: `0x03`, `0x85`, `0x86`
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
