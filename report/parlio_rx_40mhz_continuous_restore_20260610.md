# PARLIO RX 40MHz Continuous Restore

Date: 2026-06-10

## Goal

Restore the ESP32-P4 PARLIO RX test firmware for long-duration external capture of `GPIO48` `PARLIO_RX_CLK_PAD_OUT_IDX`, focusing on the more stable continuous-RX direction instead of the earlier finite transaction requeue path.

## Restored firmware variant

Restored `main.c` to the previously validated:

- `PARLIO RX + GDMA`
- `16-bit`
- `PLL_F160M -> 40MHz`
- `Internal Software Enable`
- `CLK_OUT = GPIO48`
- `force_gpio48_matrix_output(PARLIO_RX_CLK_PAD_OUT_IDX)`
- single `parlio_rx_unit_receive(...)`
- `partial_rx_en = 1`
- no finite transaction ring
- no `receive_from_isr` requeue logic

This matches the earlier `infinite partial receive` direction and avoids the known `finite transaction + ISR requeue` path that previously showed about `27us` gap every about `832ms`.

## Build result

Build succeeded in:

- `code/hbprobe`

Generated app:

- `build/hbprobe.bin`

## Flash result

Flashed successfully to:

- `COM23`

## Runtime confirmation

UART log after flash confirmed the restored PARLIO image is running:

- `App version: 568a9e2-dirty`
- `boot ok`
- `GPIO48 force out: idx=186 out_sel=186 oen_sel=1 oe=1`
- `PARLIO config summary: width=16 clk_src=PLL_F160M exp_clk=40000000 ...`
- `buffer address/size: ... / 262144 bytes (internal_dma, align=64)`

## Current intent of this build

This build is for external waveform observation only:

- long-time capture of `GPIO48`
- verify whether `40MHz` RX sample clock remains continuous
- no protocol decode
- no trigger logic
- no ring/RLE/USB logic

## Files changed

- `code/hbprobe/main/main.c`

