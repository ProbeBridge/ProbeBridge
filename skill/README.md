# HBProbe Flash and USB HS Stress Scripts

Workspace-level helper scripts for the ESP32-P4 project in `code/hbprobe`.

## Environment

- ESP-IDF: `G:\esp32-s3\esp-idf`
- Default flash port: `COM23`
- USB device: `0D28:0205`
- WinUSB interface: `MI_02`
- Benchmark endpoints:
  - OUT: `0x01`
  - single IN: `0x81`
  - dual IN: `0x85`, `0x86`
  - triple IN: `0x85`, `0x86`, `0x87`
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

Run the standard test set:

```powershell
python .\skill\stress_hbprobe.py -t 10 -r 3 --skip-echo
```

Run single-IN plus dual-IN tests:

```powershell
python .\skill\stress_hbprobe.py -t 10 -r 3 --skip-echo --multi-in --triple-in --all-in --async-depth 8
```

Results are written to:

```text
skill/hbprobe_stress_results.json
```

Direct one-off commands:

```powershell
python .\code\hbprobe\tools\hbprobe_bulk.py in -t 10 -s 1048576 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py multiin -t 10 -s 1048576 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py triplein -t 10 -s 1048576 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py allin -t 10 -s 262144 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py out -t 10 -s 1048576
python .\code\hbprobe\tools\hbprobe_bulk.py stats
```

Sweep IN benchmark parameters:

```powershell
python .\skill\sweep_hbprobe_in.py --seconds 2
```

The current best host chunk size is usually `262144` bytes.

## GPIO Logic Analyzer Capture

Capture CH5/CH6/CH7 and automatically start a short triple-IN benchmark after
the Kingst LA5016 is armed:

```powershell
python .\skill\capture_hbprobe_gpio.py --bench triplein --bench-seconds 1 --samplerate 100MHz --samples 5000000
```

The default trigger is `CH5=r`. Captures are written under:

```text
capture/hbprobe_gpio
```
