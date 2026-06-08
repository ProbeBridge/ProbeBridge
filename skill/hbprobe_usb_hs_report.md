# HBProbe USB HS Report

Date: 2026-06-08

## Current Firmware Shape

- ESP32-P4 project: `code/hbprobe`
- VID/PID: `0D28:0205`
- Windows driver path: DAPLink CMSIS-DAP v2 compatible WinUSB on `MI_02`
- CDC ACM remains on `MI_00/MI_01`
- Benchmark bulk endpoints on `MI_02`:
  - OUT: `0x01`
  - IN: `0x81`
  - extra IN endpoints: `0x85`, `0x86`, `0x87`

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
- The working design keeps a single WinUSB vendor interface (`MI_02`) and adds the extra IN endpoints there.
- A temporary single-interface / four-IN-endpoint profile also failed Windows enumeration on this host, so it was not kept.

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
`0x88` while keeping CDC ACM.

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

## Next Optimization Targets

- Sweep async queue depth and transfer size on the PC side.
- Reduce per-transfer completion cost in the firmware hot path.
- Verify DWC2 `GHWCFG2.arch` at runtime to confirm internal DMA mode.
- Investigate why adding endpoint `0x88` breaks Windows enumeration.
