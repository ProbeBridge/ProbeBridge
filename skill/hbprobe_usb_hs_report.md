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

## 60 MB/s USB HS Target Interpretation

The benchmark scripts report application payload bytes per second. For USB 2.0
high speed bulk transfers, `60 MB/s` is the signaling line rate, not the
maximum bulk payload rate. With 512-byte HS bulk packets and the usual maximum
of 13 packets per 125 us microframe, the payload ceiling is:

```text
512 bytes * 13 packets * 8000 microframes/s = 53.248 MB/s
```

The current triple-IN result of about `40.38 MB/s` is therefore roughly 76% of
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

- OUT: `29.92`, `29.86 MB/s`
- Single IN `0x81`: `23.15`, `23.10 MB/s`
- Dual IN `0x85+0x86`: `38.29`, `38.32 MB/s`
- Triple IN `0x85+0x86+0x87`: `40.40`, `40.35 MB/s`

After adding GPIO trace pulses and restoring the stable DAPLink composite
descriptor, a short verification run produced:

```powershell
python .\skill\stress_hbprobe.py -t 3 -r 1 --skip-echo --timeout-ms 5000 --multi-in --triple-in --async-depth 8
```

- OUT: `29.83 MB/s`
- Single IN `0x81`: `22.55 MB/s`
- Dual IN `0x85+0x86`: `38.12 MB/s`
- Triple IN `0x85+0x86+0x87`: `40.36 MB/s`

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
53.25 MB/s HS bulk payload ceiling. A fourth IN endpoint experiment (`0x88`)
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
  `40.59 MB/s`, so the bottleneck is not simply the number of host-read IN
  endpoints.

Firmware experiments:

- Moving LA IN resubmit into TinyUSB `xfer_isr` built, flashed, and enumerated,
  but did not improve throughput (`triplein` remained about `40.43 MB/s`).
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

- OUT: `29.87 MB/s`
- Single IN `0x81`: `22.53 MB/s`
- Dual IN `0x85+0x86`: `38.01 MB/s`
- Triple IN `0x85+0x86+0x87`: `40.45 MB/s`
- All existing IN `0x81+0x85+0x86+0x87`: `40.50 MB/s`

Short sweep:

```powershell
python .\skill\sweep_hbprobe_in.py --directions triplein,allin --chunk-sizes 262144,1048576 --depths 4,8 --seconds 2
```

- Best result: `allin`, chunk `262144`, depth `4`, `40.48 MB/s`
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

- OUT: `29.56 MB/s`
- DAP IN `0x81`: `25.20 MB/s`
- Bridge IN `0x82`: `25.34 MB/s`
- LA IN `0x85+0x86`: `39.92 MB/s`
- All current IN endpoints: `40.79 MB/s`

Short sweep under the new interface layout:

```powershell
python .\skill\sweep_hbprobe_in.py --directions in,bridgein,lain,allin --chunk-sizes 262144 --depths 4,8 --seconds 2
```

- Best result: `allin`, chunk `262144`, depth `8`, `40.84 MB/s`
- LA dual-IN result: `39.98 MB/s`

## 2026-06-08 Product Benchmark Targets

The benchmark target matrix is now tracked in:

```text
skill/hbprobe_benchmark_targets.json
```

Target policy:

- CDC ACM: at least `3.75 MB/s` in each direction when running alone.
- DAPLink v2 / CMSIS-DAP v2: align to top-tier SEGGER J-Link Pro/Ultra
  debug capability, using `4.0 MB/s` RAM download, `50 MHz` target interface,
  and `100 MHz` SWO as the reference class. The USB bulk transport guard is
  `12.5 MB/s` in each direction so the DAP transport is not the bottleneck for
  J-Link-class debug and SWO traffic.
- SWO: `100 MHz` sample/line reference, equivalent to `12.5 MB/s` raw line
  rate. The sustained USB stream target is `12.5 MB/s`, with `10 MB/s` decoded
  payload as the engineering minimum.
- HB Bridge: at least FT2232H-parity class `40 MB/s` in each direction,
  with `50 MB/s` payload as the stretch target for near-HS-line-rate work.
- LA: at least FT2232H-parity class `40 MB/s` IN, with `50 MB/s`
  payload as the stretch target.

SEGGER reference used for the DAPLink target:

- Current SEGGER J-Link comparison lists J-Link Pro PoE, J-Link Pro, and
  J-Link Ultra at `4.0 MB/s` download into RAM, `50 MHz` max target interface
  speed, `100 MHz` max SWO speed, and `10 MBd` max VCOM speed.
- Official reference pages checked on 2026-06-08:
  `https://www.segger.com/products/debug-probes/j-link/` and
  `https://www.segger.com/products/debug-probes/j-link/models/j-link-ultra/`.

The `50 MB/s` stretch target is used instead of literal `60 MB/s`
because the scripts report payload rate, while `60 MB/s` is the USB HS
signaling rate. The HS bulk payload ceiling is about `53.25 MB/s`.

Current product target run:

```powershell
python .\skill\stress_hbprobe.py --product-targets -t 3 -r 1 --timeout-ms 5000 --async-depth 8
python .\skill\evaluate_hbprobe_targets.py
```

Results:

- CDC ACM PC-to-device: `missing`, measurement path not implemented yet.
- CDC ACM device-to-PC: `missing`, measurement path not implemented yet.
- DAPLink v2 USB transport PC-to-device: `29.77 MB/s`, pass against the
  `12.5 MB/s` J-Link-class transport guard.
- DAPLink v2 USB transport device-to-PC: `25.40 MB/s`, pass against the
  `12.5 MB/s` J-Link-class transport guard.
- DAPLink v2 RAM download-to-target benchmark: `missing`, needed to prove
  the `4.0 MB/s` J-Link-class debug-download target.
- DAPLink v2 target interface clock benchmark: `missing`, needed to prove
  the `50 MHz` J-Link-class SWD/JTAG target.
- SWO sustained USB stream: `missing`, needed to prove `12.5 MB/s`.
- SWO decoded payload: `missing`, needed to prove `10 MB/s`.
- HB Bridge PC-to-device: `29.65 MB/s`, fail against `40 MB/s`.
- HB Bridge device-to-PC: `25.42 MB/s`, fail against `40 MB/s`.
- LA device-to-PC: `39.90 MB/s`, fail against FT2232H-parity class
  `40 MB/s` and below the `50 MB/s` stretch target.

Next benchmark work:

- Add a CDC ACM throughput mode before judging the CDC target.
- Add a SWO capture/forward benchmark before judging the J-Link-class SWO
  target.
- Optimize Bridge OUT/IN independently; current bridge paths are still using
  generic benchmark buffers and do not meet the FT2232H-parity target.
- Replace the static LA source with the planned CPU producer/RLE ring benchmark
  so LA IN reflects the real sampling pipeline.

## 2026-06-08 Bridge Multi-Endpoint Pass

Endpoint budget finding:

- ESP32-P4 HS DWC2 is configured in TinyUSB as `ep_count=16`,
  `ep_in_count=8`, FIFO RAM `4096` bytes.
- Current stable product layout already uses IN endpoint numbers `1` through
  `6`: DAP `0x81`, Bridge `0x82`, CDC notify `0x83`, CDC data `0x84`, and LA
  `0x85/0x86`.
- Adding Bridge `0x07/0x87` as a second OUT/IN pair built and flashed, but
  Windows enumerated the parent composite device in error state. This matches
  the earlier `0x88` failure pattern and indicates the practical limit is the
  DWC2 IN endpoint/TX FIFO budget, not simply USB descriptor syntax.
- The checked-in version therefore keeps Bridge single-IN `0x82` and adds only
  a second Bridge OUT endpoint `0x07`. `bcdDevice` was bumped to `0x0106`.

Current Bridge endpoint layout:

```text
Bridge OUT: 0x02, 0x07
Bridge IN:  0x82
```

Validation:

- Firmware build: pass.
- Flash on `COM23`: pass.
- Windows enumeration: pass after removing the extra Bridge IN.
- Three-process WinUSB open test: pass for DAP, Bridge, and LA.

Benchmark updates:

```powershell
python .\skill\stress_hbprobe.py --product-targets -t 3 -r 1 --timeout-ms 5000 --async-depth 8
python .\skill\evaluate_hbprobe_targets.py
```

Product-suite result:

- DAPLink v2 USB transport PC-to-device: `36.35 MB/s`, pass.
- DAPLink v2 USB transport device-to-PC: `25.60 MB/s`, pass.
- Bridge PC-to-device with dual OUT: `31.92 MB/s`, fail against `40 MB/s`.
- Bridge device-to-PC with single IN: `25.63 MB/s`, fail against `40 MB/s`.
- LA device-to-PC: `40.09 MB/s`, pass against `40 MB/s`.

One-off Bridge OUT comparison:

```powershell
python .\code\hbprobe\tools\hbprobe_bulk.py bridgeout1 -t 3 -s 262144 --timeout-ms 5000
python .\code\hbprobe\tools\hbprobe_bulk.py bridgeout -t 3 -s 262144 --timeout-ms 5000 --async-depth 4
```

- Single Bridge OUT `0x02`: `30.41 MB/s`.
- Dual Bridge OUT `0x02+0x07`: best short run `35.15 MB/s`.

Interpretation:

- Adding the second OUT endpoint helps, but not enough to meet the `40 MB/s`
  bridge target. The remaining OUT bottleneck is likely OUT transfer completion
  and resubmit cadence, RX FIFO pressure, and host/libusb scheduling.
- Bridge IN remains single-endpoint-limited because adding another IN endpoint
  breaks enumeration in the current CDC+DAP+Bridge+LA composite shape.
- For Bridge IN to reach FT2232H-parity while LA keeps dual IN, the next
  useful direction is not adding more fixed IN endpoints. Better options are:
  use an ISR fast path for immediate single-IN resubmit, reduce per-transfer
  overhead, or define an alternate high-performance bridge/LA profile that
  reallocates IN endpoint budget when LA is not active.

## 2026-06-08 Bridge Dual-IN FIFO Patch

The Bridge dual-IN failure was confirmed to be FIFO allocation, not the
endpoint-count limit. The ESP32-P4 HS spec allows eight active IN endpoints
including EP0 IN. With Bridge `0x87` added, the product layout reaches exactly
that count:

```text
EP0 IN
0x81 DAP IN
0x82 Bridge IN0
0x83 CDC notification IN
0x84 CDC data IN
0x85 LA IN0
0x86 LA IN1
0x87 Bridge IN1
```

Patch applied in the vendored TinyUSB DWC2 driver:

- Keep DAP, Bridge, and LA HS bulk IN FIFOs at `128 words` each, equal to one
  `512 byte` HS bulk packet.
- Shrink only CDC data IN `0x84` to `16 words` so the additional Bridge IN FIFO
  fits.
- Keep the normal RX FIFO sizing path, because shrinking RX FIFO made OUT
  throughput drop sharply.

The first experimental patch shrank DAP/Bridge bulk IN FIFOs to `64 words`.
It enumerated but DAP/Bridge IN measured `0.00 MB/s`, confirming that those
HS bulk IN FIFOs need at least one full-packet FIFO in this path.

Current endpoint layout:

```text
DAP:    OUT 0x01, IN 0x81
Bridge: OUT 0x02, OUT 0x07, IN 0x82, IN 0x87
LA:     OUT 0x03, IN 0x85, IN 0x86
CDC:    notify IN 0x83, data OUT 0x04, data IN 0x84
```

Validation:

- Firmware build: pass.
- Flash on `COM23`: pass.
- Windows enumeration: pass.
- Three-process WinUSB open test: pass for DAP, Bridge, and LA.

Product-suite result:

```powershell
python .\skill\stress_hbprobe.py --product-targets -t 3 -r 1 --timeout-ms 5000 --async-depth 8
python .\skill\evaluate_hbprobe_targets.py
```

- DAPLink v2 USB transport PC-to-device: `35.99 MB/s`, pass.
- DAPLink v2 USB transport device-to-PC: `24.34 MB/s`, pass.
- Bridge PC-to-device with dual OUT: `31.69 MB/s`, fail against `40 MB/s`.
- Bridge device-to-PC with dual IN: `40.20 MB/s`, pass against `40 MB/s`.
- LA device-to-PC: `39.96 MB/s`, slightly below `40 MB/s` in this product run.

Direct Bridge IN comparison:

```powershell
python .\code\hbprobe\tools\hbprobe_bulk.py bridgein1 -t 3 -s 262144 --timeout-ms 5000 --async-depth 8
python .\code\hbprobe\tools\hbprobe_bulk.py bridgein -t 3 -s 262144 --timeout-ms 5000 --async-depth 8
```

- Single Bridge IN `0x82`: `24.74 MB/s`.
- Dual Bridge IN `0x82+0x87`: `40.03 MB/s`.

IN sweep:

```powershell
python .\skill\sweep_hbprobe_in.py --directions in,bridgein,lain,allin --chunk-sizes 262144 --depths 4,8 --seconds 2 --timeout-ms 5000
```

- DAP IN: `24.44` to `24.47 MB/s`.
- Bridge dual-IN: `39.87` to `39.99 MB/s`.
- LA dual-IN: `39.99` to `40.15 MB/s`.
- All current IN endpoints: best `40.93 MB/s`.

Current interpretation:

- Bridge can now reach LA-class IN throughput while preserving the three
  independent WinUSB interfaces.
- Bridge OUT is still the main gap. Dual OUT remains around `31-35 MB/s`, so
  the next work should target OUT RX FIFO/resubmit cadence and host async write
  behavior.
- CDC data IN now uses a very small TX FIFO. CDC throughput still needs its own
  benchmark before this FIFO patch can be considered production-safe.

## 2026-06-08 FIFO Budget and Best Measured Speed

DWC2 FIFO basis:

- ESP32-P4 HS DWC2 FIFO RAM: `1024 words` / `4096 bytes`.
- DMA descriptor reserve with TinyUSB `ep_count=16`: `32 words`.
- FIFO allocation top after DMA reserve: `992 words`.
- Shared OUT RX FIFO: `304 words` / `1216 bytes`.
- Total allocated IN TX FIFO: `674 words` / `2696 bytes`.
- RX + IN TX FIFO currently used: `978 words` / `3912 bytes`.
- Remaining margin before `dfifo_top`: `14 words` / `56 bytes`.

Current per-function FIFO and highest measured payload speed:

| Function | Interface | Endpoints | Dedicated IN TX FIFO | OUT FIFO Use | Highest Measured Speed |
| --- | --- | --- | ---: | --- | --- |
| EP0 control | control | IN `0x80`, OUT `0x00` | `16 words` / `64 bytes` | shared RX FIFO | not benchmarked |
| CDC ACM notify | `MI_00/MI_01` | notify IN `0x83` | `2 words` / `8 bytes` | none | not benchmarked |
| CDC ACM data | `MI_00/MI_01` | OUT `0x04`, IN `0x84` | `16 words` / `64 bytes` | shared RX FIFO | not benchmarked; target is `3.75 MB/s` each direction |
| CMSIS-DAP v2 | `MI_02` | OUT `0x01`, IN `0x81` | `128 words` / `512 bytes` | shared RX FIFO | OUT `35.99 MB/s`, IN `24.47 MB/s` |
| DAP SWO stream | `MI_02` planned path | likely DAP-side IN stream | included in DAP IN budget unless a new endpoint is added | shared RX FIFO for control | not benchmarked; target is `12.5 MB/s` raw stream, `10 MB/s` decoded |
| HB Bridge | `MI_03` | OUT `0x02+0x07`, IN `0x82+0x87` | `256 words` / `1024 bytes` | shared RX FIFO | OUT `31.69 MB/s`, IN `40.20 MB/s` |
| Logic Analyzer | `MI_04` | OUT `0x03`, IN `0x85+0x86` | `256 words` / `1024 bytes` | shared RX FIFO for control | IN `40.15 MB/s` |

Aggregate observations:

- OUT endpoints do not each own a separate TX FIFO. They share the single DWC2
  RX FIFO, so adding OUT endpoints increases scheduling/resubmit pressure more
  than static FIFO use.
- The current active high-bandwidth IN budget is DAP `128 words`, Bridge
  `256 words`, and LA `256 words`, for `640 words` / `2560 bytes`.
- Bridge and LA both use dual IN endpoints with one 512-byte packet of TX FIFO
  per endpoint. This is why both can reach about `40 MB/s` IN in isolation.
- CDC data IN is intentionally reduced to `16 words`; CDC throughput still
  needs a dedicated test before this FIFO tradeoff is production-safe.
- `allin` is not a product function, but the best aggregate IN measurement so
  far is `40.93 MB/s`, showing that the current limit is below the theoretical
  HS bulk payload ceiling of about `53.25 MB/s`.

## 2026-06-08 HB Probe Basic DAP/CDC/SWO Pass

Scope correction:

- This firmware pass is the **HB probe basic** profile.
- The active USB descriptor is CDC ACM plus CMSIS-DAP v2 only:
  - `MI_00/MI_01`: CDC ACM, interface string `HB Probe Basic CDC`.
  - `MI_02`: WinUSB CMSIS-DAP v2, interface string `HB Probe Basic CMSIS-DAP v2`.
- Bridge and LA product endpoints are intentionally not present in this basic
  descriptor. Product-profile Bridge/LA measurements above remain historical
  data from the full composite profile, not this basic firmware image.

Build and flash:

- ESP32-P4 build: pass.
- Flash on `COM23`: pass.
- Latest flashed normal image size: `0x92140`; app partition free space remains
  `43%`.
- Windows CDC port after re-enumeration: `COM26`.

Windows CDC display name:

- Firmware strings were changed to `HB Probe Basic` and `HB Probe Basic CDC`.
- Windows still displays the inbox `usbser.sys` port as `USB Serial Device
  (COM26)` / `USB 串行设备 (COM26)` on this machine.
- Added `skill/set_hbprobe_cdc_friendly_name.ps1` for a local administrator
  FriendlyName override such as `HB Probe Basic CDC (COM26)`. This is a local
  Device Manager display-name override, not a USB descriptor requirement.

DAPLink v2 status:

```json
{
  "vendor": "Arm",
  "product": "DAPLink CMSIS-DAP",
  "serial": "0001A0000000",
  "capabilities": "15",
  "packet_size": 512
}
```

Measured basic-profile throughput:

| Path | Command | Result |
| --- | --- | ---: |
| EP0 stats control read | `benchmark_dap_cdc_swo.py ep0 -t 3` | `0.313 MB/s` |
| CDC USB-only device-to-PC | `benchmark_dap_cdc_swo.py cdc-usb-rx --port COM26 -t 3` | `9.339 MB/s` |
| CDC USB-only PC-to-device | `benchmark_dap_cdc_swo.py cdc-usb-tx --port COM26 -t 3` | `1.024 MB/s` |
| CDC USB-only bidirectional | `benchmark_dap_cdc_swo.py cdc-usb-bidir --port COM26 -t 3` | RX `9.116 MB/s`, TX `2.279 MB/s` |
| CMSIS-DAP `SWO_Data` synthetic USB transport | `benchmark_dap_cdc_swo.py swo-usb -t 3` | `3.627 MB/s` |
| Raw CMSIS-DAP bulk OUT | `hbprobe_bulk.py out -t 3 -s 262144` | `35.81 MB/s` |
| Raw CMSIS-DAP bulk IN | `hbprobe_bulk.py in -t 3 -s 524288 --async-depth 16` | `25.86 MB/s` |

Interpretation:

- DAP raw bulk IN/OUT is already far above the practical debug requirement.
  The target file now treats `10 MB/s` as the DAP minimum and `20 MB/s` as the
  sufficient line. Do not spend more FIFO or endpoint budget on DAP throughput;
  reserve those resources for CDC, HB bridge, LA, and future dedicated streams.
- The `SWO_Data` benchmark is a CMSIS-DAP command/response loop with about
  `508` bytes per transaction, so `3.627 MB/s` reflects protocol polling
  overhead rather than the USB HS bulk ceiling.
- CDC ACM on Windows is limited by the `usbser.sys`/COM-port path and is not a
  valid proxy for raw HS bulk maximum throughput. The real UART CDC and SWO
  functional paths remain limited by the ESP32-P4 UART requirement of
  `5 Mbps`, about `0.5 MB/s` of 8N1 payload.

H750 target status:

- `code/h750tb` Cube Makefile project builds successfully.
- P4 CMSIS-DAP v2 is visible to pyOCD as `Arm HB Probe Basic`, serial
  `0001A0000000`.
- OpenOCD can open the CMSIS-DAP v2 interface and reports SWD/SWO-UART support,
  but cannot read the STM32H750 DP IDR:

```text
Error: Error connecting DP: cannot read IDR
```

- Retried at `1000 kHz` and `100 kHz`; both failed the same way.
- Attempted Kingst LA5016 capture on SWDIO `CH8`, SWCLK `CH9`, SWO `CH10` with
  trigger `CH9=r`. The capture did not produce an `.sr` file, consistent with
  no observed SWCLK trigger during the OpenOCD attempt. The next SWD debug step
  should first verify P4 GPIO48 toggling with a simple GPIO/DAP_SWJ_Clock test,
  then convert any successful capture using:

```powershell
python .\skill\sr_to_dsview_fast.py <input.sr> --force
```

SWD pin minimal-system test, 2026-06-08:

- Added a temporary `HBPROBE_PIN_TOGGLE_TEST` path in `main.c`. It is committed
  disabled by default (`0`). When enabled, reset enters a dead loop and toggles:
  - GPIO47 / SWDIO
  - GPIO48 / SWCLK
  - GPIO53 / SWO
  - GPIO5/6/7 mirrors for SWDIO/SWCLK/SWO
- Flashed the temporary minimal image successfully on `COM23`; app image size
  was `0x2b4e0`.
- Capture command used a no-trigger long enough window, then converted to
  DSView `.dsl`:

```powershell
python .\skill\capture_h750_swd.py --name min_pin_toggle_mirror_5_10 `
  --samplerate 20MHz --duration-sec 0.2 --capture-timeout 10 `
  --channels CH5,CH6,CH7,CH8,CH9,CH10 --no-trigger --no-stimulus
```

- Capture outputs:
  - `capture\h750_swd\min_pin_toggle_mirror_5_10_20260608_173758.sr`
  - `capture\h750_swd\min_pin_toggle_mirror_5_10_20260608_173758.dsl`
- Edge summary:

| LA channel | Intended signal | Edge count in 0.2 s | Result |
| --- | --- | ---: | --- |
| CH5 | GPIO5 mirror of SWDIO | `29005` | stable square wave |
| CH6 | GPIO6 mirror of SWCLK | `29005` | stable square wave |
| CH7 | GPIO7 mirror of SWO | `29005` | stable square wave |
| CH8 | GPIO47 / SWDIO target path | `1912` | narrow glitches only, not a valid square wave |
| CH9 | GPIO48 / SWCLK target path | `0` | no edge observed |
| CH10 | GPIO53 / SWO target path | `29005` | stable square wave |

Interpretation:

- The firmware loop and GPIO write path are working; mirrors on GPIO5/6/7 are
  stable.
- GPIO53/SWO is visible on LA CH10 and follows the loop.
- GPIO47/SWDIO and GPIO48/SWCLK are not visible as valid signals on LA CH8/CH9.
  This rules out CMSIS-DAP, TinyUSB, OpenOCD timing, and FreeRTOS scheduling as
  the root cause of the missing SWCLK.
- The next hardware check should probe GPIO47 and GPIO48 at the P4 pad/nearest
  accessible via, then at the H750 SWD header/test point. Current evidence
  points to a routing, mux, solder, or LA-channel connection issue on those two
  paths.
- After the test, `HBPROBE_PIN_TOGGLE_TEST` was set back to `0`, normal HB Probe
  firmware was rebuilt/flashed on `COM23`, and `benchmark_dap_cdc_swo.py
  dap-info` passed.

Final follow-up: GPIO47/GPIO48 are valid, but are 1.8V on this EV board setup.
The earlier captures used the analyzer's 3.3V logic setting/threshold and
therefore missed the 1.8V waveform. Repeating the measurement in 1.8V mode
shows waveforms on both pins.

H750 unpowered retest:

- The H750 target board power was disconnected and the same minimal GPIO
  toggle image was flashed again.
- Capture command:

```powershell
python .\skill\capture_h750_swd.py --name min_pin_toggle_h750_unpowered `
  --samplerate 20MHz --duration-sec 0.2 --capture-timeout 10 `
  --channels CH5,CH6,CH7,CH8,CH9,CH10 --no-trigger --no-stimulus
```

- Capture outputs:
  - `capture\h750_swd\min_pin_toggle_h750_unpowered_20260608_174838.sr`
  - `capture\h750_swd\min_pin_toggle_h750_unpowered_20260608_174838.dsl`
- Edge summary with H750 unpowered:

| LA channel | Intended signal | Edge count in 0.2 s | Result |
| --- | --- | ---: | --- |
| CH5 | GPIO5 mirror of SWDIO | `29004` | stable square wave |
| CH6 | GPIO6 mirror of SWCLK | `29005` | stable square wave |
| CH7 | GPIO7 mirror of SWO | `29004` | stable square wave |
| CH8 | GPIO47 / SWDIO target path | `1178` | narrow glitches only, not a valid square wave |
| CH9 | GPIO48 / SWCLK target path | `0` | no edge observed |
| CH10 | GPIO53 / SWO target path | `29004` | stable square wave |

- Conclusion: disconnecting H750 power did not restore GPIO47/GPIO48 waveforms
  on CH8/CH9. This rules out the powered H750 target actively driving or
  clamping SWDIO/SWCLK as the primary cause. The next check should focus on
  ESP32-P4 Function EV Board GPIO47/GPIO48 header pins, the exact LA probe
  connection, and any series/0-ohm/net-selection path between the P4 pads and
  `CNN_GPIO47`/`CNN_GPIO48`.
- After the unpowered retest, `HBPROBE_PIN_TOGGLE_TEST` was set back to `0`,
  normal HB Probe firmware was rebuilt/flashed on `COM23`, and
  `benchmark_dap_cdc_swo.py dap-info` passed again at
  `2026-06-08T17:49:52+0800`.

ESP32-P4 Function EV Board v1.4 schematic check:

- Official schematic added under:
  `downloads\ESP32-P4\official_materials\devkit\esp32-p4-function-ev-board-v1.4-schematics.pdf`
- SHA256:
  `1FB6CAD68914F66CA88DB9660A13C05405A70B37B549F7B2B0C4DA26E197E780`
- A text extraction used for net-name searches is also stored as:
  `downloads\ESP32-P4\official_materials\devkit\esp32-p4-function-ev-board-v1.4-schematics.txt`
- The v1.4 schematic does not show Ethernet PHY conflicts with the current SWD
  pin choices:

| HB Probe signal | P4 GPIO | v1.4 schematic net | ETH PHY conflict |
| --- | ---: | --- | --- |
| SWDIO | GPIO47 | `CNN_GPIO47` | no |
| SWCLK | GPIO48 | `CNN_GPIO48` | no |
| SWO | GPIO53 | `CNN_GPIO53` | no |

- The on-board IP101GRI Ethernet PHY RMII/control nets map to the following P4
  GPIOs in the schematic:

| ETH net | P4 GPIO |
| --- | ---: |
| `RMII_RXDV` | GPIO28 |
| `RMII_RXD0` | GPIO29 |
| `RMII_RXD1` | GPIO30 |
| `MDC` | GPIO31 |
| `RMII_TXD0` | GPIO34 |
| `RMII_TXD1` | GPIO35 |
| `RMII_TXEN` | GPIO49 |
| `RMII_CLK` | GPIO50 |
| `PHY_RSTN` | GPIO51 |
| `MDIO` | GPIO52 |

- Conclusion: the missing/invalid CH8 and CH9 waveforms are not explained by
  the board's Ethernet PHY. Continue by checking GPIO47/GPIO48 at the P4 pad,
  series/0-ohm links if present, and the exact LA probe point/header pins for
  `CNN_GPIO47` and `CNN_GPIO48`.

1.8V pad-domain resolution:

- The official schematic shows GPIO44~GPIO48, including GPIO47/SWDIO and
  GPIO48/SWCLK, in the `VDDPST_5` pad domain. On the Function EV Board this
  domain is supplied by `ESP_LDO_VO4`, labelled `1V8/3V3 (SDIO)`.
- On the tested board, GPIO47 and GPIO48 are powered at `1.8V`. The logic
  analyzer must therefore be set to 1.8V mode, or the sigrok threshold should be
  lowered to about `0.9V`:

```powershell
python .\skill\capture_h750_swd.py --name h750_openocd_swd `
  --samplerate 100MHz --samples 10000000 --capture-timeout 30 `
  --threshold 0.9-0.9 --channels CH8,CH9,CH10 --trigger CH9=r --openocd
```

- GPIO53/SWO is on a different pad domain and was visible with the previous
  3.3V analyzer setting, which is why SWO looked correct while SWDIO/SWCLK did
  not.
- This also explains the earlier OpenOCD failure against the STM32H750: direct
  1.8V SWDIO/SWCLK from the P4 EV board may not meet a 3.3V H750 SWD input-high
  requirement. For reliable H750 debug, either move SWDIO/SWCLK to P4 GPIOs in
  a 3.3V pad domain or add a proper 1.8V-to-3.3V level translator for SWDIO
  bidirectional turnaround and SWCLK.
