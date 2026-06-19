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

Open the TX board USB Serial/JTAG port and type:

```text
help
gray16 20000000
counter16 20000000
counter8 40000000
walking16 1000000
status
stop
```

The frequency is the PARLIO TX sample/clock frequency. For `gray16` and
`counter16`, D0 toggles at half of this frequency. `walking16` repeats a
one-hot 16-bit lane pattern for channel mapping checks.
