# PARLIO RX GPIO48 3.3V Restore

Date: 2026-06-10

## Goal

Restore the board-side LDO configuration so the `GPIO48` / `VDDPST_5` domain is driven at `3.3V` for the current PARLIO RX `40MHz CLK_OUT` test firmware.

## Change

Recovered `board_power_init()` from the earlier `d80a04b...` line of development and added it back to:

- `code/hbprobe/main/main.c`

Implementation:

- include `esp_ldo_regulator.h`
- acquire `ESP_LDO_VO4`
- configure channel `4` to `3300 mV`
- call `board_power_init()` at the start of `app_main()`

## Build / Flash

- Build: success
- Flash target: `COM23`
- Flash: success

## Runtime confirmation

UART boot log confirms the power-domain setup is active:

- `board power: ESP_LDO_VO4 configured to 3.3V for VDDPST_5/GPIO48 domain`

The same boot also confirms the PARLIO clock-out path is still active:

- `boot ok`
- `GPIO48 force out: idx=186 out_sel=186 oen_sel=1 oe=1`
- `PARLIO config summary: width=16 ... exp_clk=40000000 ...`

## Files changed

- `code/hbprobe/main/main.c`

