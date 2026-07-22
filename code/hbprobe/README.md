# HBProbe ESP32-P4 USB HS Bulk Benchmark

This is the first firmware slice for validating the ESP32-P4 native USB 2.0
High-Speed device port with raw vendor bulk endpoints.

## Device

- VID: `0x0D28`
- PID: `0x0205`
- Interfaces: CDC ACM + three WinUSB vendor interfaces
- DAP WinUSB interface: `MI_02`, OUT `0x01`, IN `0x81`
- Bridge WinUSB interface: `MI_03`, OUT `0x02`, `0x07`, IN `0x82`, `0x87`
- LA WinUSB interface: `MI_04`, OUT `0x03`, IN `0x85`, `0x86`
- HS bulk MPS: `512`
- FS fallback MPS: `64`

The ESP32-P4 HS port uses the chip's dedicated USB 2.0 D+/D- pins. Do not plug
the PC test cable into the USB-Serial-JTAG or the USB 1.1 GPIO port if your
board exposes multiple USB connectors.

## Build and Flash

Install ESP-IDF with ESP32-P4 support, then:

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\hbprobe
idf.py set-target esp32p4
idf.py build
idf.py -p COMx flash monitor
```

`esp_tinyusb` is pulled by the ESP-IDF component manager from
`main/idf_component.yml`.

## PC Benchmark

Install the Python dependency:

```powershell
cd G:\agent_test_project\daplinkv2_hw\code\hbprobe
python -m pip install -r tools\requirements.txt
```

On Windows this uses the DAPLink HS WinUSB descriptor path for `0D28:0205`, so
manual Zadig binding should not be needed. The Python requirements include
`libusb-package` on Windows so PyUSB can load a libusb backend DLL. Linux
normally works without Zadig, but udev permissions may be needed.

Run one-way throughput tests:

```powershell
python tools\hbprobe_bulk.py out -t 10 -s 1048576
python tools\hbprobe_bulk.py in -t 10 -s 1048576
python tools\hbprobe_bulk.py in -t 10 -s 1048576 --async-depth 8
python tools\hbprobe_bulk.py bridgeout -t 10 -s 262144 --async-depth 8
python tools\hbprobe_bulk.py bridgeout1 -t 10 -s 262144
python tools\hbprobe_bulk.py bridgein -t 10 -s 262144 --async-depth 8
python tools\hbprobe_bulk.py lain -t 10 -s 262144 --async-depth 8
python tools\hbprobe_bulk.py allin -t 10 -s 262144 --async-depth 8
python tools\hbprobe_bulk.py echo -t 10 -s 65536
python tools\hbprobe_bulk.py stats
```

## FPGA SPI/QSPI Bridge

The FPGA bridge uses GP-SPI3 pins:

- CS `IO48`, SCK `IO47`, DQ0/MOSI `IO46`, DQ1/MISO `IO36`, IRQ `IO33`
- DQ2 `IO49` to FPGA pin 9 and external LA CH15
- DQ3 `IO50` to FPGA pin 11 and external LA CH14

The FPGA programming JTAG route is:

- TCK `IO32`, TMS `IO26`, TDI `IO27`, TDO `IO23`

The SPI ILA_SYS debug image can be captured through the same USB-to-SPI bridge:

```powershell
python tools\hbprobe_fpga_spi.py ila-capture --clock 1000000 --mode 0 --post-depth 8 --force-trigger --out-prefix capture\fpga_spi_ila
python tools\hbprobe_fpga_spi.py ila-capture --clock 1000000 --mode 0 --post-depth 8 --trigger-mask 0x00020000 --trigger-value 0x00020000 --no-force-trigger --out-prefix capture\fpga_spi_ila_bus_rd
```

For the Stage-A SPI ILA debug image, use `--profile stage-a` so exported
VCD/SR/DSL channels use Stage-A signal names. `--after-arm-write ADDR=VALUE`
can start Stage-A immediately after arming ILA, for example to capture the first
`desc_wr_en` event:

```powershell
python tools\hbprobe_fpga_spi.py ila-capture --clock 1000000 --mode 0 --profile stage-a --post-depth 16 --trigger-mask 0x00000002 --trigger-value 0x00000002 --no-force-trigger --after-arm-write 0x40=0x01 --out-prefix capture\spi_stage_a_desc_wr
```

Each capture writes `.vcd`, `.sr`, and `.dsl` files. The `.dsl` file is produced
with `skill\sr_to_dsview_fast.py` so DSView can open it directly.

Detailed FPGA build, OpenOCD SRAM programming, SPI smoke test, ILA register map,
and capture/export examples are documented in the frontend repository:

```text
G:\agent_test_project\gw1nlv4qn88_frontend\integration\global_oversample_capture_verify_20260708\docs\spi_ila_openocd_spi_usage_20260709.md
G:\agent_test_project\gw1nlv4qn88_frontend\integration\global_oversample_capture_verify_20260708\docs\spi_stage_a_ila_probe_20260709.md
```

The EP0 vendor bridge keeps the legacy single-bit SPI transfer mode and adds a
minimal QSPI mode where opcode/address stay on DQ0 and only the data phase uses
DQ0..DQ3. For the current FPGA QSPI ILA_SYS build:

```powershell
python tools\hbprobe_fpga_spi.py config --clock 1000000
python tools\hbprobe_fpga_spi.py read 0x00
python tools\hbprobe_fpga_spi.py qwrite 0x80 "de ad be ef 01 23 45 67"
python tools\hbprobe_fpga_spi.py qread 0x80 8
python tools\hbprobe_fpga_spi.py qspi-smoke --clock 1000000
python tools\hbprobe_fpga_spi.py release
```

Vendor request `0x96` explicitly removes the SPI3 devices, frees the bus, holds
CS high/SCK low, and releases the data and IRQ pins as inputs. The DSI delay
commands issue this release in a `finally` path, including after a failed
register operation, so later SWD SPI or JTAG selection does not inherit a stale
FPGA-SPI owner.

## P4 DSI TX to FPGA Payload Sweep

`HBPROBE_ENABLE_DSI_TX=ON` adds the guarded two-lane DSI payload test without
removing CMSIS-DAP, the USB bridge, or LA functions. Even when compiled in,
DSI boots in `OFF`: it does not enable the DSI peripheral or acquire LDO3 until
an explicit `START` request passes the FPGA `d5` ID/version and high-Z safety
checks. CSI and DSI share a MIPI/LDO owner and cannot run at the same time.
The same owner also serializes OV2710 diagnostics and Gowin programming. While
DSI is active, the firmware rejects Gowin programming, raw SWD memory access,
and DAP/JTAG commands that can mutate FPGA state. USB detach and bus reset only
notify the dedicated DSI lifecycle task; peripheral teardown never runs in the
USB callback.
On MCU boot, the module reads only FPGA identity first. It releases stale
arm/termination state only for the recognized `d5/22` through `d5/28` DSI
checkers; every other FPGA image, including `d5/29`, receives no register access
beyond the two identity reads and no writes. A failed synchronous START stalls
EP0 by design.
The host tool follows that STALL with STATUS and reports the device
`last_error` plus FPGA status and termination state in the original exception.

The project-local `dsi_components/esp_lcd` override keeps the verified
TxClkEsc ceil/minimum-divider fix and 500 ms PHY PLL/stop-state timeouts. Build
with or without the test module using separate directories:

```powershell
idf.py -B build_dsi -DHBPROBE_ENABLE_DSI_TX=ON build
idf.py -B build_no_dsi -DHBPROBE_ENABLE_DSI_TX=OFF build
```

The device control ABI is little-endian and uses vendor requests `0xB0..0xB5`:

| Request | Direction | Payload |
| --- | --- | --- |
| `0xB0` CONFIG | OUT | 28-byte versioned mode/rate/PCLK/geometry structure |
| `0xB1` START | OUT | zero length; synchronous guarded start |
| `0xB2` STOP | OUT | zero length; hold FPGA termination before power-down |
| `0xB3` STATUS | IN | 108-byte lifecycle, safety, and DSI register status |
| `0xB4` CLEAR | OUT | zero length; clear FPGA checker counters |
| `0xB5` SNAPSHOT | IN | 112-byte atomic snapshot with twelve 64-bit counters |

Use `tools/hbprobe_dsi_tx.py` to control one point or sweep for the maximum
error-free effective payload rate. Its default USB timeout is 5 seconds because
START completes synchronously on EP0.

```powershell
python tools\hbprobe_dsi_tx.py status
python tools\hbprobe_dsi_tx.py sweep --mode raw --lane-mbps 80:1000:20 --pclk-khz auto --width 1920 --height 64 --soak 5 --repeat 3 --csv dsi_sweep.csv
python tools\hbprobe_dsi_tx.py config --mode prbs31 --lane-mbps 800 --pclk-khz 96000 --width 1920 --height 64
python tools\hbprobe_dsi_tx.py start
python tools\hbprobe_dsi_tx.py stats
python tools\hbprobe_dsi_tx.py stop
python tools\hbprobe_dsi_tx.py delay-status
python tools\hbprobe_dsi_tx.py delay-set --lane0 24 --lane1 28
python tools\hbprobe_dsi_tx.py delay-set --lane0 24 --lane1 28 --clock 32
python tools\hbprobe_dsi_tx.py delay-set --lane0 24 --lane1 28 --clock 32 --phase 2
python tools\hbprobe_dsi_tx.py delay-train --lane-mbps 720 --pclk-khz auto --csv dsi_taps.csv
python tools\hbprobe_dsi_tx.py sweep --delay-lane0 24 --delay-lane1 28 --lane-mbps 680:760:20 --pclk-khz auto --width 1920 --height 64
python tools\hbprobe_dsi_tx.py sweep --phase 2 --lane-mbps 720 --pclk-khz auto --width 1920 --height 64
```

Dynamic IODELAY commands are accepted only for an inactive, fully released
`d5/24..d5/28` FPGA image that advertises the delay controller. The tool
verifies both the HBProbe DSI lifecycle status and direct FPGA identity/safety
registers, writes lane targets at `0x38/0x39`, applies through `0x3a`, waits for
the `0x3b` request/ack handshake, and checks applied taps at `0x3c/0x3d`. Both
`--delay-lane0` and `--delay-lane1` are required when attaching one tap pair to
a payload sweep. The `d5/26` through `d5/28` profiles additionally expose the clock
target, applied tap, and state at `0x3e..0x40`; one apply updates all three taps
while RX reset is held. `d5/27` inherits this ABI and resets/re-arms receiver
session state at each DSI session boundary. `d5/28` adds a two-bit gearbox phase
target at `0x41` and status at `0x42`: applied phase, write permission, ready,
busy, calibration-active, aligner-hold, and supported flags. `--phase 0..3`
writes and reads back only the target while DSI is stopped and released; there
is no phase commit register, and the FPGA replays that target at every following
session start. A fixed `sweep --phase N` therefore sets the phase once before
all independent starts. Direct FPGA register access is
closed with request `0x96` on both success and failure paths before control
returns to the caller.

For the minimal `d5/22` raw-wire diagnostic, use the fixed trace profile. It
is deliberately limited to the already validated 2-lane, 80 Mbps/lane,
4 MHz, 64x16 RGB565 timing with H porches 8/4/8 and V porches 1/1/1. Mode
`trace` ignores configurable rate and geometry fields; STATUS reports these
effective values and a 2048-byte framebuffer.

RAW and RAW_TRACE inverse-encode each desired two-byte wire word into the
RGB565 framebuffer by swapping the 5-bit red/blue fields. This compensates
the DPI-to-DSI RGB565 packing while leaving the PRBS31 line format unchanged;
PRBS31 needs separate whole-line qualification before changing its encoding.

```powershell
python tools\hbprobe_dsi_tx.py trace-capture --words-out capture\dsi_trace.bin --wire-out capture\dsi_wire.bin
python tools\hbprobe_dsi_tx.py trace-capture --repeat 30 --interval-ms 0 --keep-going
python tools\hbprobe_dsi_tx.py trace-read
```

`trace-capture` configures raw increment data, starts DSI, forces a 512-word
FPGA capture, and always performs the guarded STOP before using the existing
`0x90..0x93` FPGA-SPI USB ABI and `0x96` release request. STOP first writes
release-hold while DSI and
LDO3 remain powered, requires HS inactive and FPGA termination register
`0x28=0x04`, then removes the panel, bus, LDO, and shared MIPI owner. The
retained trace is read only after STATUS is `OFF` and inactive.
`--repeat` reuses the same USB connection for complete configure/start/stop/read
iterations. An interval of zero deliberately stresses immediate restart;
`--keep-going` records later iterations after a failure. When output paths are
specified for a repeated run, the tool appends `_001`, `_002`, and so on.

If FPGA natural-entry diagnostics show an HS entry but no `0xb8` alignment byte,
firmware safely releases FPGA termination, removes the panel and DSI bus,
power-cycles LDO3, and rebuilds the complete link. It makes at most three link
attempts for one START request; these internal rebuilds do not increment the
user-visible start/stop counters or release the shared MIPI owner. LP samples
while FPGA release-hold is active are diagnostic only and are not treated as an
idle requirement.

The checker validates FPGA `d5/22`, read-safe status, capture count and format,
all sample-index tags, duplicated HS markers, frozen hash/last word, and the
first complete `DT=0x0e`, WC=128 long packet. It prints that packet's first 64
payload bytes and requires a strict `+1` cyclic sequence with an even byte
phase, accepting modulo-128 or modulo-256 wrapping. The reported phase and
byte/pixel rotation are independent of the packet offset in the trace. CSI-2
CRC16 is checked separately. The optional words file contains 512
little-endian 32-bit trace words; the wire file contains 1024 bytes interleaved
as lane0 then lane1. This short trace is for raw connectivity/protocol
diagnosis, not a high-rate signoff or a replacement for the `d5/23..28`
long-running payload sweep.

The `d5/24` RAW checker derives its expected phase from the line word count, so
RAW width must be a multiple of 128 pixels (`2 * width` is then divisible by
256). Firmware and host validation both enforce this constraint. The fixed
64-pixel RAW_TRACE diagnostic and PRBS31 mode are exempt.

The sweep reports DSI payload bandwidth, FPGA-accepted good-user bandwidth,
aggregate two-lane utilization, checked bits, bit errors, and BER. Effective
bandwidth is strictly `good_user_bytes * 8 / FPGA_counter_time`; corrupted
payload is never counted as effective. FPGA `d5/23` supports raw and PRBS31
checking. The timing-focused `d5/24` image supports raw checking; its CRC32C
and sequence counters are not implemented and must read zero, while native
CRC16, raw-pattern bit errors, checked bits, and protocol errors remain valid.
The `d5/25` through `d5/28` `crc16-fmax` images use only the native CSI packet
CRC16 plus protocol checks to qualify the physical DSI link. They do not
compare payload
bytes against the intended P4 framebuffer, so it cannot detect a repeatable
framebuffer-generation error that also has a valid transmitted CRC. For this
profile, `bits_checked` reports CRC16 coverage rather than a bit-error
denominator, `BER` is always `n/a`, and PASS depends only on nonzero traffic and
coverage with zero `crc16_fail` and `protocol_errors`. Its effective bandwidth
uses the FPGA-provided CRC-valid `good_user_bytes` count directly; the host does
not infer good bytes from packet or payload counters.

The validated main-firmware baseline uses the custom d5/25 FPGA receiver with
dynamic lane taps 34/34. At 720 Mbps/lane and 1920x4092, three final one-second
runs delivered 1277.393 to 1277.424 Mbps with zero CRC16/protocol failures. During a
separate safety test, OpenOCD was rejected while DSI remained active and
error-free; after STOP the same interface read Gowin JTAG ID `0x1100381b`.
The detailed FPGA and signal-integrity report is in the frontend repository at
`integration/p4_dsi_raw_fmax_20260721/reports/hardware_crc25_official_vs_custom_20260722.md`.

`out` measures PC-to-P4 bulk OUT sink throughput. `in` measures P4-to-PC bulk IN
source throughput on the DAP endpoint `0x81`. `bridgeout` writes both Bridge
OUT endpoints `0x02` and `0x07` concurrently; `bridgeout1` keeps the old
single-OUT comparison. `bridgein` reads Bridge IN endpoints `0x82` and `0x87`
concurrently; `bridgein1` keeps the single-IN comparison. `lain` reads LA
endpoints `0x85` and `0x86` concurrently.
`allin` claims all three vendor interfaces in one process and reads all current
IN endpoints. `echo` verifies bidirectional data correctness but is not the
maximum one-way bandwidth case.

On Windows, three product processes should open the WinUSB device interface
path for `MI_02`, `MI_03`, or `MI_04` by `DeviceInterfaceGUIDs`. The libusb
benchmark script is for throughput measurement and opens by VID/PID, which is
not the intended multi-process production access path.

Run the product target suite from the workspace root:

```powershell
cd G:\agent_test_project\daplinkv2_hw
python .\skill\stress_hbprobe.py --product-targets -t 10 -r 3 --timeout-ms 5000 --async-depth 8
python .\skill\evaluate_hbprobe_targets.py
```

## Notes

The benchmark uses vendor bulk interfaces so the measurement is dominated by
USB bulk transfer scheduling and TinyUSB/DWC2 buffering.
`0D28:0205` matches the DAPLink HS bulk project in `G:\daplink_hs\daplink` and
is used here only for local compatibility testing; allocate or license a
production VID/PID before shipping hardware.

The hot source path submits DMA-capable RAM buffers directly with
`usbd_edpt_xfer()`. Local submit and transfer-complete callbacks are marked
`IRAM_ATTR`, and benchmark buffers use `DMA_ATTR` so they are not placed in
PSRAM or QSPI flash.
