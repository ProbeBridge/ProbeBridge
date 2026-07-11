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
```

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
