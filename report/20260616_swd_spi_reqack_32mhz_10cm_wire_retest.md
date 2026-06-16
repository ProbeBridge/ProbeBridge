# SWD SPI ReqAck 32 MHz 10 cm Wire Retest

Date: 2026-06-16

## Scope

Retest `spi-reqack-dummy` IDCODE reads after replacing the approximately
20 cm DuPont wire with an approximately 10 cm wire.

No firmware changes were made in this step.

## Results

32 MHz:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 10000 --mode-clock-khz 32000 --iterations 100 --swd-request 0x02 --keep-mode --timeout-ms 5000
```

Result:

```text
ack ok/wait/fault/error/protocol=0/0/0/0/100
last_ack=0x07
last_data=0x00000000
```

26.666 MHz control:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 10000 --mode-clock-khz 26666 --iterations 100 --swd-request 0x02 --keep-mode --timeout-ms 5000
```

Result:

```text
ack ok/wait/fault/error/protocol=100/0/0/0/0
last_ack=0x01
last_data=0x6ba02477
```

## Conclusion

Shortening the DuPont wire to about 10 cm did not fix the true 32 MHz
`spi-reqack-dummy` failure. The 26.666 MHz control remains stable, so the target
and lower-speed SWD path are still valid.

This reinforces the previous conclusion: the main 32 MHz failure is the current
combined SPI T0 request timing, not simply external wire length or LA input
loading.

## Final Device State

P4 was restored to dedicated SWD mode:

```text
io_mode=5
dedicated_enabled=1
swclk_out_sel=222
swdio_out_sel=223
```
