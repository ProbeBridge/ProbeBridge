# ESP32-P4 TX Testbench Serial Control

Date: 2026-06-19

## Goal

Create a separate firmware project for the second ESP32-P4 board so it can act as a PARLIO TX waveform source for HBProbe LA validation. Control must use the built-in USB Serial/JTAG console because there is no extra high-speed USB cable for the second board.

## Files Added

- `code/esp32p4_tb/CMakeLists.txt`
- `code/esp32p4_tb/main/CMakeLists.txt`
- `code/esp32p4_tb/main/esp32p4_tb.c`
- `code/esp32p4_tb/sdkconfig.defaults`
- `code/esp32p4_tb/.gitignore`
- `code/esp32p4_tb/README.md`

## Behavior

The new firmware is TX-only. It does not use HBProbe HS USB and does not depend on PSRAM.

Serial commands:

- `help`
- `status`
- `stop`
- `gray16 <freq_hz>`
- `counter16 <freq_hz>`
- `counter8 <freq_hz>`
- `walking16 <freq_hz>`

`freq_hz` is the PARLIO TX sample clock. For `gray16` and `counter16`, D0 toggles at `freq_hz / 2`.
`walking16` repeats a one-hot 16-bit lane pattern for channel mapping checks.

## Pin Mapping

| TX GPIO | LA GPIO | LA Channel |
| ---: | ---: | ---: |
| 26 | 39 | LA0 |
| 27 | 40 | LA1 |
| 28 | 41 | LA2 |
| 29 | 42 | LA3 |
| 30 | 43 | LA4 |
| 31 | 44 | LA5 |
| 32 | 45 | LA6 |
| 33 | 46 | LA7 |
| 20 | 47 | LA8 |
| 21 | 48 | LA9 |
| 22 | 49 | LA10 |
| 6 | 50 | LA11 |
| 13 | 52 | LA12 |
| 14 | 53 | LA13 |
| 15 | 54 | LA14 |
| 12 | 11 | LA15 |
| 17 | 16 | external RX clock |

## Implementation Notes

- PARLIO TX data width is 8-bit for `counter8`, 16-bit for `counter16` and `gray16`.
- TX clock output is GPIO17.
- Payload buffer is allocated as 64-byte aligned internal DMA memory:
  `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`.
- `gray16` and `counter16` use 65536 16-bit samples, so the loop payload is 131072 bytes.
- `counter8` uses 256 8-bit samples.
- `walking16` uses a 64-byte cache-line-aligned payload: 32 samples, two repeated 16-sample one-hot cycles.
- PARLIO loop transmission is enabled. The payload is cache-synced before TX start.

## Build Result

Command:

```bash
cd code/esp32p4_tb
. /Users/franklong/esp/esp-idf/export.sh
idf.py set-target esp32p4
idf.py build
```

Result: passed.

Output binary:

```text
code/esp32p4_tb/build/esp32p4_tb.bin
```

Binary size:

```text
0x2ef50 bytes
```

## Flash/Test Status

The user confirmed that `/dev/cu.usbmodem11401` is the second ESP32-P4 PARLIO TX testbench board.

Flash command:

```bash
cd code/esp32p4_tb
. /Users/franklong/esp/esp-idf/export.sh
idf.py -p /dev/cu.usbmodem11401 flash
```

Result: passed.

Flashed chip:

```text
ESP32-P4 revision v1.3
MAC 30:ed:a0:e3:10:ef
USB mode USB-Serial/JTAG
```

Serial smoke test:

```bash
status
gray16 20000000
status
```

Result:

```text
status pattern=none frequency_hz=0 payload_bytes=0 tx_clk_gpio=17 last_error=0x00000000 internal_free=609364 internal_largest=385024
ok started pattern=gray16 frequency_hz=20000000 payload_bytes=131072
status pattern=gray16 frequency_hz=20000000 payload_bytes=131072 tx_clk_gpio=17 last_error=0x00000000 internal_free=476120 internal_largest=385024
```

The testbench is currently running `gray16 20000000`.

During the first serial smoke test, USB Serial/JTAG returned empty reads when no command was pending, so the original prompt logic repeatedly printed `tb>`. The prompt was changed to print once at boot and once after each received command.

## Next Step

Validate the generated GPIO17 clock and GPIO26..33/20/21/22/6/13/14/15/12 data lanes with DSLogic and HBProbe LA.
