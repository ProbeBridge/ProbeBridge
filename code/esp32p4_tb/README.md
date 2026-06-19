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
