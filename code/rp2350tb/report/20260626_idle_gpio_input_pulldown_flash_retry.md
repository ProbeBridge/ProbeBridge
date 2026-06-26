# Idle GPIO Input Pull-down Flash Retry

Date: 2026-06-26

## Scope

Retried downloading the firmware built for commit `14dc539`, which changes the idle/default GPIO state to input pull-down.

## Download Steps

The board was visible as the application CDC interface:

```text
COM29 USB Serial Device USB\VID_CAFE&PID_4010&MI_00
```

Entered bootrom through CDC:

```text
python tools/enter_bootrom.py --transport cdc --port COM29
bootrom request sent via cdc
```

The bootrom disk appeared as:

```text
N: RP2350 FAT
```

Downloaded:

```text
Copy-Item build\pico2\parallel_tx_hid.uf2 N:\parallel_tx_hid.uf2 -Force
```

## Post-download Check

After copying the UF2, the `N:` bootrom disk disappeared and the application enumerated again:

```text
COM29 USB Serial Device USB\VID_CAFE&PID_4010&MI_00
HID VID_CAFE PID_4010 Parallel TX HID
```

CDC `status` returned:

```text
running=0 mode=0 edge=0 requested_clk=1000000 actual_clk=1000000 sys_clk=150000000 pio_clkdiv=75 seed=0x00000001 rng=0x00000000 counter=0x0000 burst=65536 loaded=0 sent=0 remaining=0 blocks=0 dma=0 fifo_empty=1
```

## Result

Flash retry passed. The board is running the updated application firmware.
