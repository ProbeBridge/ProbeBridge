# HBProbe USB HS Report

Date: 2026-06-08

## Current Firmware Shape

- ESP32-P4 project: `code/hbprobe`
- VID/PID: `0D28:0205`
- CDC ACM remains on `MI_00/MI_01`
- Windows WinUSB interfaces:
  - `MI_02`: `CMSIS-DAP v2`, OUT `0x01`, IN `0x81`
  - `MI_03`: `HBProbe Bridge`, OUT `0x02`, IN `0x82`
  - `MI_04`: `HBProbe Logic Analyzer`, OUT `0x03`, IN `0x85`, `0x86`
- The USB layout is now aligned to the product goal of three independent PC
  processes: DAPLink, USB-to-I2C/GPIO/SPI bridge, and LA.

## Hot Path Placement

- Source benchmark buffers use `DMA_ATTR`.
- Local source submit path and transfer-complete callbacks use `IRAM_ATTR`.
- IN source mode submits DMA-capable RAM buffers with `usbd_edpt_xfer()`.
- The path is intended to use DWC2 internal DMA, not CPU FIFO writes.
- GPIO trace pins were added for LA-assisted bottleneck checks:
  - GPIO5 / LA `CH5`: IN submit pulse
  - GPIO6 / LA `CH6`: IN transfer-complete callback pulse
  - GPIO7 / LA `CH7`: endpoint claim/xfer failure pulse

## Driver Binding Findings

- Adding a separate `MI_03` vendor interface worked at the USB configuration level, but it needed a second WinUSB binding.
- A second MS OS 2.0 function subset caused Windows to report a parent composite-device error on this setup.
- The early benchmark baseline kept a single WinUSB vendor interface (`MI_02`)
  and added extra IN endpoints there.
- A temporary single-interface / four-IN-endpoint profile also failed Windows enumeration on this host, so it was not kept.
- Later product-shape descriptor work fixed the multi-function MS OS 2.0
  descriptor lengths and bumped `bcdDevice` to `0x0105`. Windows now binds
  `MI_02`, `MI_03`, and `MI_04` independently as WinUSB devices.

## Four-IN Failure Investigation

The most likely root cause is ESP32-P4 DWC2 HS FIFO RAM pressure, not Windows
WinUSB binding itself.

- TinyUSB reports ESP32-P4 DWC2 HS FIFO size as 4096 bytes / 1024 words.
- With DMA enabled, the driver reserves two DMA descriptor areas, leaving
  `dfifo_top = 1024 - 2 * 16 = 992` words before RX/TX FIFO allocation.
- A HS bulk OUT endpoint raises `GRXFSIZ` to about 304 words:
  `13 + 1 + 2 * (512 / 4 + 1) + 2 * 16 = 304`.
- TX FIFO usage for the stable composite shape is:
  EP0 IN 16 words, CDC notify 2 words, CDC data IN 128 words, DAP IN 128
  words, and each extra LA IN endpoint 128 words.
- Three extra LA IN endpoints fit with the CDC ACM interface. A fourth extra
  LA IN endpoint would require another 128-word TX FIFO and crosses the
  `dfifo_top >= request + GRXFSIZ` allocation check.

This explains the observed parent composite-device error when adding endpoint
`0x88` while keeping CDC ACM and the older single-vendor-interface benchmark
layout.

## 480 Mbit/s Target Interpretation

The benchmark scripts report application payload bytes per second. For USB 2.0
high speed bulk transfers, `480 Mbit/s` is the signaling line rate, not the
maximum bulk payload rate. With 512-byte HS bulk packets and the usual maximum
of 13 packets per 125 us microframe, the payload ceiling is:

```text
512 bytes * 13 packets * 8000 microframes/s * 8 = 425.984 Mbit/s
```

The current triple-IN result of about `323 Mbit/s` is therefore roughly 76% of
the practical HS bulk payload ceiling, not 67% of a reachable payload target.
The remaining gap is most likely a combination of DWC2 endpoint service cost,
interrupt/callback overhead, Windows/libusb scheduling, and FIFO partitioning
limits that prevent simply adding more IN endpoints in the current composite
descriptor.

## Latest Measured Results

Command:

```powershell
python .\skill\stress_hbprobe.py -t 5 -r 2 --skip-echo --timeout-ms 5000 --multi-in --triple-in --async-depth 8
```

Results:

- OUT: `239.38`, `238.84` Mbit/s
- Single IN `0x81`: `185.21`, `184.79` Mbit/s
- Dual IN `0x85+0x86`: `306.33`, `306.53` Mbit/s
- Triple IN `0x85+0x86+0x87`: `323.19`, `322.77` Mbit/s

After adding GPIO trace pulses and restoring the stable DAPLink composite
descriptor, a short verification run produced:

```powershell
python .\skill\stress_hbprobe.py -t 3 -r 1 --skip-echo --timeout-ms 5000 --multi-in --triple-in --async-depth 8
```

- OUT: `238.63` Mbit/s
- Single IN `0x81`: `180.37` Mbit/s
- Dual IN `0x85+0x86`: `304.99` Mbit/s
- Triple IN `0x85+0x86+0x87`: `322.91` Mbit/s

Windows enumeration after flashing:

- `USB Composite Device`: OK
- `USB Serial Device (COM26)`: OK
- `CMSIS-DAP v2`: OK

GPIO capture verification:

```powershell
python .\skill\capture_hbprobe_gpio.py --bench triplein --bench-seconds 0.5 --samplerate 50MHz --samples 1000000 --capture-timeout 10 --no-convert
```

- Capture file: `capture/hbprobe_gpio/hbprobe_usb_in_20260608_132441.sr`
- Kingst LA5016 returned `998265` samples.
- Trigger and GPIO trace path are usable for CH5/CH6/CH7 timing checks.

The dual-IN and triple-IN tests prove that multiple IN endpoints hide part of
the single-endpoint scheduling gap, but they do not yet reach the approximate
426 Mbit/s HS bulk payload ceiling. A fourth IN endpoint experiment (`0x88`)
caused Windows to report the parent composite device in error state, so the
checked-in firmware uses the three-extra-IN-endpoint design.

## 2026-06-08 Follow-Up Optimization Pass

Parameter sweep:

- Host chunk size `262144` bytes performs slightly better and more consistently
  than `1048576` bytes for IN tests.
- `async_depth` values `4`, `8`, and `16` are effectively equivalent once the
  host has enough queued transfers.
- `allin` was added to read all existing IN endpoints
  (`0x81+0x85+0x86+0x87`) without adding new descriptors. It measured about
  `324.73` Mbit/s, so the bottleneck is not simply the number of host-read IN
  endpoints.

Firmware experiments:

- Moving LA IN resubmit into TinyUSB `xfer_isr` built, flashed, and enumerated,
  but did not improve throughput (`triplein` remained about `323.42` Mbit/s).
  The checked-in firmware keeps the conservative task-level callback path.
- Passing a P4 L2MEM non-cache alias (`0x8ff...`) as the DWC2 IN DMA buffer
  built and flashed, but the USB device did not enumerate. This experiment was
  reverted. The DWC2 DMA register path appears to require the normal L2MEM
  address domain used by TinyUSB/ESP-IDF.

Current script defaults now use `262144` byte chunks for IN-focused tests, and
`skill/sweep_hbprobe_in.py` records repeatable sweep data.

Final verification after reverting non-beneficial firmware experiments:

```powershell
python .\skill\stress_hbprobe.py -t 3 -r 1 --skip-echo --timeout-ms 5000 --multi-in --triple-in --all-in --async-depth 8
```

- OUT: `238.95` Mbit/s
- Single IN `0x81`: `180.23` Mbit/s
- Dual IN `0x85+0x86`: `304.10` Mbit/s
- Triple IN `0x85+0x86+0x87`: `323.62` Mbit/s
- All existing IN `0x81+0x85+0x86+0x87`: `323.97` Mbit/s

Short sweep:

```powershell
python .\skill\sweep_hbprobe_in.py --directions triplein,allin --chunk-sizes 262144,1048576 --depths 4,8 --seconds 2
```

- Best result: `allin`, chunk `262144`, depth `4`, `323.86` Mbit/s
- Sweep output: `skill/hbprobe_in_sweep_results.json`

## Next Optimization Targets

- Reduce or bypass repeated `esp_cache_msync()` clean cost for the static IN
  source buffer without changing the DMA-visible address domain.
- Inspect DWC2/TinyUSB DMA descriptor support to see whether larger chained IN
  transfers can be submitted instead of a single `uint16_t` transfer length.
- Verify DWC2 `GHWCFG2.arch` at runtime to confirm internal DMA mode.
- Keep GPIO CH5/CH6/CH7 available for measuring submit/complete gaps during the
  next low-level DWC2 experiment.

## 2026-06-08 Product USB Layout Pass

Implemented and flashed a product-oriented composite device:

```text
MI_00/MI_01  CDC ACM
MI_02        CMSIS-DAP v2 WinUSB
MI_03        HBProbe Bridge WinUSB
MI_04        HBProbe Logic Analyzer WinUSB
```

Endpoint budget:

- DAP: OUT `0x01`, IN `0x81`
- Bridge: OUT `0x02`, IN `0x82`
- LA: OUT `0x03`, IN `0x85`, `0x86`

Windows enumeration after flashing:

- `USB Composite Device`: OK
- `USB Serial Device (COM26)`: OK
- `CMSIS-DAP v2`: OK on `MI_02`
- `HBProbe Bridge`: OK on `MI_03`
- `HBProbe Logic Analyzer`: OK on `MI_04`

WinUSB process isolation:

```powershell
python .\skill\open_hbprobe_winusb_interfaces.py --seconds 3
```

Result: three separate child processes opened the DAP, Bridge, and LA WinUSB
device interface paths concurrently. This validates the Windows access model
needed by three product applications. The libusb benchmark path still opens the
composite device by VID/PID and is not the intended proof for multi-process
production access.

Single-process bulk verification:

```powershell
python .\skill\stress_hbprobe.py -t 3 -r 1 --skip-echo --timeout-ms 5000 --bridge-in --la-in --all-in --async-depth 8
```

- OUT: `236.45` Mbit/s
- DAP IN `0x81`: `201.62` Mbit/s
- Bridge IN `0x82`: `202.73` Mbit/s
- LA IN `0x85+0x86`: `319.35` Mbit/s
- All current IN endpoints: `326.33` Mbit/s

Short sweep under the new interface layout:

```powershell
python .\skill\sweep_hbprobe_in.py --directions in,bridgein,lain,allin --chunk-sizes 262144 --depths 4,8 --seconds 2
```

- Best result: `allin`, chunk `262144`, depth `8`, `327.11` Mbit/s
- LA dual-IN result: `318.99` to `319.78` Mbit/s
