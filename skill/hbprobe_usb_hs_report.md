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

## Driver Binding Findings

- Adding a separate `MI_03` vendor interface worked at the USB configuration level, but it needed a second WinUSB binding.
- A second MS OS 2.0 function subset caused Windows to report a parent composite-device error on this setup.
- The working design keeps a single WinUSB vendor interface (`MI_02`) and adds the extra IN endpoints there.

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

The dual-IN and triple-IN tests prove that multiple IN endpoints hide part of
the single-endpoint scheduling gap, but they do not yet reach the 480 Mbit/s USB
HS line rate. A fourth IN endpoint experiment (`0x88`) caused Windows to report
the parent composite device in error state, so the checked-in firmware uses the
three-extra-IN-endpoint design.

## Next Optimization Targets

- Sweep async queue depth and transfer size on the PC side.
- Reduce per-transfer completion cost in the firmware hot path.
- Verify DWC2 `GHWCFG2.arch` at runtime to confirm internal DMA mode.
- Investigate why adding endpoint `0x88` breaks Windows enumeration.
