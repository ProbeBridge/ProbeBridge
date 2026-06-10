# ESP32-P4 Minimal PARLIO RX Continuous Sampling Test

Date: 2026-06-10

## Goal

Build a minimal ESP-IDF firmware that only validates:

- PARLIO RX
- GDMA-backed continuous receive
- 16-bit sample bus
- Internal 40 MHz sample clock derived from `PLL_F160M_CLK`
- Clock output routed to `GPIO48`

No trigger, decode, RLE, PC tool, CMSIS-DAP, CDC, or USB function is included in this test firmware.

## Implemented

Project:

- `code/hbprobe`

Main files changed:

- `code/hbprobe/main/main.c`
- `code/hbprobe/main/CMakeLists.txt`
- `code/hbprobe/sdkconfig.defaults`
- `code/hbprobe/sdkconfig`

### Pin map used

Original LA pin map was restored after the later pin-change request was withdrawn:

- LA0 `GPIO20`
- LA1 `GPIO21`
- LA2 `GPIO22`
- LA3 `GPIO23`
- LA4 `GPIO24`
- LA5 `GPIO25`
- LA6 `GPIO26`
- LA7 `GPIO27`
- LA8 `GPIO32`
- LA9 `GPIO33`
- LA10 `GPIO36`
- LA11 `GPIO37`
- LA12 `GPIO38`
- LA13 `GPIO45`
- LA14 `GPIO46`
- LA15 `GPIO47`
- CLK_OUT `GPIO48`

Reserved future DAPLink pins in this temporary firmware:

- future CDC GPIOs: `GPIO3`, `GPIO4`
- SWO: `GPIO5`
- T_NRST: `GPIO6`
- SWCLK: `GPIO7`
- SWDIO: `GPIO8`

## Firmware behavior

### PARLIO RX setup

- Uses official ESP-IDF `driver/parlio_rx.h`
- `data_width = 16`
- `clk_src = PARLIO_CLK_SRC_PLL_F160M`
- `exp_clk_freq_hz = 40000000`
- `clk_out_gpio_num = GPIO48`
- sampling mode is software-controlled RX via soft delimiter
- continuous receive uses:
  - `partial_rx_en = 1`
  - one large DMA-capable payload buffer

### DMA buffer

The firmware tries to allocate:

- preferred: `256 KB` internal DMA-capable buffer

This succeeded on the board used here:

- buffer address: `0x4ff40700`
- buffer size: `262144` bytes
- alignment: `64`
- memory type: `internal_dma`

### Status output

Firmware prints:

- `boot ok`
- one config summary line
- one buffer summary line
- one status line per second

No prints are issued from the high-speed receive path.

### Error counters

Counted and reported:

- `rx_fifo_overflow`
- `gdma_err` (polled from AXI GDMA RX raw interrupt status)
- `gdma_desc_empty`
- `timeout`
- `eof`
- partial receive count/bytes

## Build result

Build completed successfully under ESP-IDF 6.0.

## Flash result

Flashed successfully to:

- `COM23`

Note:

- `COM23` is kept as the board UART download path
- runtime console was moved off UART0 and back to `USB Serial JTAG`
- this avoids occupying requested LA pins `GPIO37/GPIO38`

## Runtime capture

Observed serial output includes:

- `boot ok`
- `PARLIO config summary: width=16 clk_src=PLL_F160M exp_clk=40000000 ... clk_out=48 ...`
- `buffer address/size: 0x4ff40700 / 262144 bytes (internal_dma, align=64)`
- per-second status lines

Example status:

```text
status: partial=20479 partial_bytes=81341248 eof=0 timeout=0 rx_fifo_overflow=0 gdma_err=0 gdma_desc_empty=0 fifo_cycles=1
```

## UART conflict handling

The official ESP32-P4 Function EV Board v1.4 routes the CP2102N UART bridge to `UART0`, and IDF reports those console pins on `GPIO37/GPIO38`.

The requested LA map also uses:

- LA11 `GPIO37`
- LA12 `GPIO38`

To avoid that conflict, the firmware was changed as follows:

1. `COM23` remains the flashing/download UART path
2. runtime `printf` output is moved to `USB Serial JTAG`
3. `GPIO37/GPIO38` are no longer used by the runtime UART console

This matches the later instruction to change UART pins if they conflict with the sampling pins.

## Practical conclusion

What is already validated:

- PARLIO RX driver works
- 16-bit bus configuration builds and runs
- internal 40 MHz sample clock path is configured
- continuous GDMA-backed capture is active
- firmware remains alive and prints status every second when viewed through the USB Serial JTAG console
