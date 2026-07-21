# ESP32-P4 PARLIO TX Testbench

This is a TX-only companion firmware for a second ESP32-P4 board. It is
controlled through the built-in USB Serial/JTAG console and generates PARLIO TX
patterns for the HBProbe LA board.

## Wiring

Connect the TX board to the LA board:

| TX board GPIO | LA board GPIO | LA channel |
| ---: | ---: | ---: |
| GPIO26 | GPIO39 | LA0 |
| GPIO27 | GPIO40 | LA1 |
| GPIO28 | GPIO41 | LA2 |
| GPIO29 | GPIO42 | LA3 |
| GPIO30 | GPIO43 | LA4 |
| GPIO31 | GPIO44 | LA5 |
| GPIO32 | GPIO45 | LA6 |
| GPIO33 | GPIO46 | LA7 |
| GPIO20 | GPIO47 | LA8 |
| GPIO21 | GPIO48 | LA9 |
| GPIO22 | GPIO49 | LA10 |
| GPIO6 | GPIO50 | LA11 |
| GPIO13 | GPIO52 | LA12 |
| GPIO14 | GPIO53 | LA13 |
| GPIO15 | GPIO54 | LA14 |
| GPIO12 | GPIO11 | LA15 |
| GPIO17 | GPIO16 | external RX clock |
| GND | GND | common ground |

## Serial Commands

On boot the TX board starts a continuous 10MHz `counter16` stream by default.
Open the TX board USB Serial/JTAG port to check status or override it:

```text
help
gray16 20000000
counter16 20000000
counter8 40000000
walking16 1000000
walking16 40000000 0 0
status
stop
```

The frequency is the PARLIO TX sample/clock frequency. For `gray16` and
`counter16`, D0 toggles at half of this frequency. `walking16` repeats a
one-hot 16-bit lane pattern for channel mapping checks.

Pattern commands accept optional drive caps:

```text
<pattern> <freq_hz> [data_drive] [clk_drive]
```

Drive caps are `0..3`. The default is `data_drive=1, clk_drive=1`; for the
current short crossed jumper-wire setup, `0/0` and `1/1` have both validated
40MHz walking16 raw-buffer capture without duplicate samples. Prefer the
lowest clean drive setting to reduce ringing and crosstalk.

## Clock Edge Convention

The TX firmware configures PARLIO with `shift_edge = PARLIO_SHIFT_EDGE_POS`.
ESP-IDF defines this as shifting data on the rising edge of the TX clock, so
the LA board should sample this testbench with external RX clock negative edge.

For the current two-board setup, use:

```text
TX GPIO17 -> LA GPIO16
HB LA --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg
```

The opposite positive-edge sampling mode is useful only as a diagnostic; it
has been observed to fail Gray16 continuity at 20MHz because it samples near
the TX data transition.

## Isolated MIPI DSI TX Smoke

The optional DSI image is separate from the default PARLIO behavior. It uses
the ESP32-P4 internal DSI DPI pattern generator with two data lanes at 80Mbps
per lane, a continuously high-speed clock lane (40MHz), an RGB565 DPI panel
configuration, vertical BER data, and low-power blanking transitions disabled.
On ESP32-P4 v1.3 the enabled BER VPG is observed to emit RGB888 packets even
though the normal DPI path remains configured as RGB565. The smoke path
explicitly disables frame, command, and TE acknowledgement plus bus-turn-around
because the FPGA endpoint is receive-only and cannot return a DSI LP ACK.

The moved ribbon cable maps the signals as follows:

| ESP32-P4 DSI signal | FPGA former CSI signal |
| --- | --- |
| DSI D1 | CSI D0 |
| DSI CLK | CSI D1 |
| DSI D0 | CSI CLK |

Build it without flashing:

```powershell
.\build_dsi_smoke.ps1
```

The DSI-only `dsi_components/esp_lcd` component overrides ESP-IDF's component
without modifying the ESP-IDF worktree or the normal PARLIO build. Its local
DSI bus source computes the TxClkEsc divider as
`max(2, ceil(byte_clock_mhz / 18))` and bounds both PHY-ready waits to 500ms.
All other `esp_lcd` sources and public headers come from the selected ESP-IDF
tree; the local component also carries the upstream `Kconfig` and
`sdkconfig.rename`. The build always reconfigures CMake so the override cannot
be missed. The validated ESP-IDF commit is
`fa8039b5cadb6e85dd830ff8c2c4bd73b6538aee`; the build script rejects another
commit unless `-AllowUnvalidatedIdf` is explicitly supplied. Use
`-IdfPath <path>` when ESP-IDF is not at `D:\hbpn\esp-idf`.

Flash it explicitly:

```powershell
.\build_dsi_smoke.ps1 -Flash -Port COM5
```

The DSI firmware boots with its PHY disabled. Before typing `start`, program
the FPGA so every former CSI HS pin is an input/high-impedance pin. The old CSI
TX image drives those pins and would contend electrically with the P4 DSI TX.
Program the FPGA SRAM image before replacing the normal HBProbe firmware,
because this isolated image does not provide CMSIS-DAP/OpenOCD services.

At boot the image holds LDO4 at 3.3V for the board pad domain and starts the
FPGA SPI3 link at 5MHz, mode 0, with DMA disabled. SPI is limited to 5MHz.
The pins are CS48, SCK47, MOSI46, MISO36, and IRQ33. They do not overlap the
DSI PHY pins, and the PARLIO testbench is not started in this build. After an
identity check, boot also issues FPGA release-hold and verifies `term=0x04` so
a P4 reset during a previous DSI run cannot leave FPGA termination enabled.

```text
fpga status
start
status
trace 512
stop
```

`start` refuses to power DSI unless it reads FPGA ID `0xd5`, release-hold
protocol version `0x22`, inactive HS state, and termination status armed
`0x00` or release-held `0x04`. Pre-arm capture-active and LP values are logged
but not fatal because they can be stale while the recovered byte clock is
stopped. Clear followed by arm must produce `term=0x00` before the DSI PHY is
enabled. After the BER generator has run for 20ms, `start` first requires a
natural LP-to-HS entry, active termination, a recovered byte clock, and a
nonzero `0xb8` count on both data lanes. Control `0x04` then starts a stable
512-word BER capture. It succeeds only with HS
active, `term=0x03`, FPGA status `(status & 0xb0) == 0xa0` (read-safe, capture
done, not active), and at least 512 new counts on the 24-bit byte counter.

`stop`, including an off-state recovery call, writes control `0x10`. An active
DSI run is not powered down until register `0x28` reads `0x04` and FPGA status
bit 3 is clear; failed confirmation deliberately leaves DSI powered. The
standalone `arm` command performs the pre-start FPGA check only while DSI is
off. `fpga status` includes the raw `term` value. `trace 512` first requires
the same read-safe capture status, then reads 512 little-endian 32-bit words
using repeated `0x0b` bursts within the non-DMA SPI FIFO limit.
Low-level diagnostics are also available:

```text
spi status
spi init 5000000
spi r8 0x03
spi w8 0x02 0x01
spi raw 0x03 0 0 0 0 0
```

Low-level `spi w8` and `spi raw` are refused while DSI is running so they
cannot bypass the release-hold protocol. Register reads remain available.

The BER VPG long-packet header is `3e c0 00 08`: data type `0x3e` (RGB888),
192-byte word count, and ECC `0x08`. Its payload is
`aa,33,f0,7f,55,cc,0f,80`, exactly 24 bytes of each value at the configured
64-pixel width. A forced trace starts at an arbitrary point in the continuous
HS stream, so validation scans for a complete header and payload at any trace
offset. Natural-entry `0xb8` counters independently prove SoT on both lanes.
The `status` command prints the TxClkEsc divider (expected `2` at 80Mbps), DSI
host/shadow state, PHY lock and stop-state bits, packet state, bridge state,
and one coherent snapshot of each host interrupt-status register.

Run the strict two-cycle board regression with the ESP-IDF Python environment:

```powershell
& "$env:USERPROFILE\.espressif\python_env\idf6.2_py3.12_env\Scripts\python.exe" `
  .\tools\validate_dsi_smoke.py --port COM5 --cycles 2
```

The checker always attempts `stop` and verifies FPGA release-hold before it
exits, including after a failed assertion.
