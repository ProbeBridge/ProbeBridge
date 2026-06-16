# SWD SPI ReqAck 32 MHz DIO LA Disconnect Retest

Date: 2026-06-16

## Scope

Retest `spi-reqack-dummy` IDCODE reads after the DIO logic-analyzer lead was
disconnected. This checks whether CH8/LA loading or wire parasitic capacitance
is the primary reason true 32 MHz fails.

No firmware changes were made in this step.

## Test Commands

32 MHz retest:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 10000 --mode-clock-khz 32000 --iterations 100 --swd-request 0x02 --keep-mode --timeout-ms 5000
```

26.666 MHz control:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 10000 --mode-clock-khz 26666 --iterations 100 --swd-request 0x02 --keep-mode --timeout-ms 5000
```

## Results

| Mode clock | Result | Last ACK | Last data |
|---:|---:|---:|---:|
| 32.000 MHz | 0/100 OK | `0x07` | `0x00000000` |
| 26.666 MHz | 100/100 OK | `0x01` | `0x6ba02477` |

The 26.666 MHz control stayed stable, so the SWD connection and target state
were still valid. True 32 MHz still failed completely with DIO disconnected
from the logic analyzer.

## Conclusion

Disconnecting the DIO LA lead did not fix the 32 MHz failure. The earlier
waveform conclusion still stands: the current combined SPI T0 timing is wrong
for true 32 MHz. The request bit timing is the main suspect, especially the
first request bit setup relative to SWCLK rising.

The most useful next firmware fix remains:

- try `TX8` request using the proven TX/mode-3 timing;
- then perform `RX4`/`RX5` for turnaround + ACK;
- only after this two-transaction variant passes, try compressing it back into
  a one-transaction command+dummy+MISO shape.

## Final Device State

P4 was restored to dedicated SWD mode after testing:

```text
io_mode=5
dedicated_enabled=1
swclk_out_sel=222
swdio_out_sel=223
```
