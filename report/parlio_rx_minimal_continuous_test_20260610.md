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

Later debug update:

- `GPIO48` was reported as having no visible `CLK_OUT`
- a direct check confirmed this minimal firmware itself does not contain any explicit `VO4/VDDPST_5` 3.3V configuration path
- firmware was updated to explicitly call `gpio_output_enable(GPIO48)` after RX unit creation and enable
- firmware was further updated to output a startup sanity waveform on `GPIO48` before PARLIO init:
  - about `1 kHz`
  - about `200 ms`
  - used only to distinguish GPIO48 pad/output path issues from PARLIO clock-generation issues
- firmware now also prints one `PARLIO hw summary` line with:
  - RX clock enable bit
  - clock source select
  - divider fields
  - `rx_start`
  - `rx_smp_mode_sel`
  - `rx_sw_en`
  - FIFO cycle counter

Board-level note:

- `GPIO48` is in the `VDDPST_5` IO power domain on the ESP32-P4 Function EV Board v1.4
- earlier board debug already showed this IO group behaves as a `1.8V` domain unless separately reconfigured
- if the oscilloscope / logic analyzer threshold is still set for `3.3V`, the 40 MHz clock can appear as "no waveform"

Subsequent diagnosis result:

- the startup `1 kHz` sanity waveform was confirmed on `GPIO48`
- therefore:
  - firmware is running
  - `GPIO48` pad and board path are valid
  - failure is narrowed to `PARLIO RX CLK_OUT`, not generic GPIO output
- `GPIO45` mirror waveform was not observed and is no longer treated as a reliable reference point

Current diagnostic firmware state:

- removed the startup sanity waveform again to avoid overlap with PARLIO output
- temporarily reduced `PARLIO` expected RX clock from `40 MHz` to `1 MHz`
- goal is to determine whether `PARLIO RX CLK_OUT` exists at all on `GPIO48`, independent of high-frequency probing limits

## clkout_diag result

The firmware was extended with a `clkout_diag` path in `main.c` only:

- keep `PARLIO RX + GDMA` active at `1 MHz`
- force-open and print both RX clock gates:
  - `HP_SYS_CLKRST.peri_clk_ctrl117.reg_parlio_rx_clk_en`
  - `LP_AON_CLKRST.hp_clk_ctrl.hp_pad_parlio_rx_clk_en`
- print these registers:
  - `PARL_IO_RX_MODE_CFG_REG`
  - `PARL_IO_RX_DATA_CFG_REG`
  - `PARL_IO_RX_GENRL_CFG_REG`
  - `PARL_IO_RX_START_CFG_REG`
  - `PARL_IO_RX_CLK_CFG_REG`
  - `PARL_IO_RX_ST0_REG`
  - `PARL_IO_RX_ST1_REG`
  - `GPIO_FUNC48_OUT_SEL_CFG_REG`
- scan GPIO matrix output index `0..255` onto `GPIO48`, one index per second
- toggle `PARL_IO.rx_clk_cfg.rx_clk_o_inv` once per second

Observed runtime facts from `COM23`:

- `PARLIO RX + GDMA` remains active
- `reg_parlio_rx_clk_en = 1`
- `hp_pad_parlio_rx_clk_en = 1`
- `rx_start = 1`
- `rx_smp_mode_sel = 2`
- `rx_sw_en = 1`
- divider fields match `PLL_F160M -> 1 MHz`
- `GPIO_FUNC48_OUT_SEL_CFG_REG` tracks the scanned matrix index correctly
- `PARL_IO_RX_CLK_CFG_REG` toggles between `0x00000000` and `0x80000000` as `rx_clk_o_inv` is flipped

Despite that:

- `GPIO48` still stays low when mapped to:
  - the nominal `PARLIO_RX_CLK_PAD_OUT_IDX = 186`
  - other scanned matrix output indexes during the scan window tested so far

Current conclusion from documentation + runtime evidence:

- this is not a missing clock-gate issue
- this is not a missing `rx_start` / `rx_sw_en` / `software delimiter` issue
- this is not a generic `GPIO48` path issue, because plain GPIO waveform output was previously confirmed
- the most likely fault domain is now the `PARLIO RX clock-out signal path` itself on ESP32-P4 / current IDF

## Forced GPIO48 matrix-output result

The next diagnostic change forced `GPIO48` into GPIO-matrix output mode after `PARLIO RX + GDMA` had already started:

- route `PARLIO_RX_CLK_PAD_OUT_IDX = 186` to `GPIO48`
- force `GPIO.func_out_sel_cfg[48].oen_sel = 1`
- force `GPIO.enable1_w1ts` for `GPIO48`
- print the resulting `out_sel / oen_sel / oe`
- then scan matrix output index `0..255`, calling the same force-output helper each second

Runtime confirmation from `COM23`:

- initial force step:
  - `GPIO48 force out: idx=186 out_sel=186 oen_sel=1 oe=1`
- scan steps:
  - `GPIO48 force out: idx=0 out_sel=0 oen_sel=1 oe=1`
  - `GPIO48 force out: idx=1 out_sel=1 oen_sel=1 oe=1`
  - ...

External observation after this change:

- with the logic analyzer set to `5 V` threshold and capture started about `300 ms` after power-up, `GPIO48` shows a continuous `1 MHz` waveform for about `1 s`

Updated conclusion:

- `PARLIO RX CLK_OUT` is observable on `GPIO48`
- the previous "no waveform" result was a measurement setup / trigger-window issue, not a dead `PARLIO RX clk_out` path
- the forced `GPIO matrix OE + out_sel` sequence is sufficient to expose the clock on the board

## Settled 1 MHz firmware state

After confirming that the waveform appears during the initial `idx=186` force step, the firmware was reduced again:

- keep `PARLIO RX + GDMA` running at `1 MHz`
- keep one-time `force_gpio48_matrix_output(PARLIO_RX_CLK_PAD_OUT_IDX)` during init
- remove the `0..255` GPIO matrix scan from the steady-state loop
- keep once-per-second status and register prints only

This makes the image suitable for stable external observation of the fixed `PARLIO RX CLK_OUT` path without the per-second matrix reroute side effect.

## Restored 40 MHz firmware state

After confirming stable `1 MHz` clock output on `GPIO48`, the same fixed-routing firmware was restored to the original target frequency:

- `PARLIO_CLK_FREQ_HZ = 40 MHz`
- keep one-time `force_gpio48_matrix_output(PARLIO_RX_CLK_PAD_OUT_IDX)` during init
- keep steady-state loop free of GPIO matrix scan / reroute activity

This is the direct verification image for continuous `PARLIO RX CLK_OUT @ 40 MHz` observation on `GPIO48`.

## 40 MHz stop-after-2.5 ms diagnosis

Observed externally:

- after power-up, `GPIO48` shows about `2.5 ms` of `40 MHz` clock, then stays low

Most likely cause:

- the PARLIO RX clock path itself is alive
- but the original test image only queued one RX receive transaction
- once that transaction ended, the RX engine no longer had a pending transaction, so `CLK_OUT` stopped with it

Firmware change for this diagnosis:

- stop using the earlier `partial_rx_en = 1` path
- use a finite RX transaction size equal to the configured `eof_data_len`
- requeue the same transaction buffer from `on_receive_done()` via `parlio_rx_unit_receive_from_isr()`
- add `requeue_ok_count` / `requeue_fail_count` to the once-per-second status print

The current flashed image keeps the same fixed `GPIO48 <- PARLIO_RX_CLK_PAD_OUT_IDX` routing and targets continuous `40 MHz` clock by maintaining the RX transaction queue in ISR context.

## 832 ms periodic gap interpretation

A later external observation refined the timing:

- `40 MHz` clock is present continuously most of the time
- a wider gap of about `27 us` appears once every about `832 ms`

This period does **not** match a single RX transaction boundary:

- sample bandwidth at `16 bit x 40 MHz` is `80 MB/s`
- one `65472-byte` RX transaction lasts about `0.818 ms`

So a literal `832 ms` cadence points to a higher-level rollover cadence, not a single-transaction refill stall.

The most plausible interpretation is:

- the previous one-transaction / one-refill scheme allowed a visible periodic queue-drain event
- the visible `~832 ms` cadence is consistent with a repeated boundary after many transaction cycles, not after one cycle

Firmware was then updated again to a pre-queued ring:

- `PARLIO_RX_QUEUE_DEPTH = 4`
- buffer split into `4` transaction slices when the full `256 KB` DMA buffer is available
- all slices are queued before capture starts
- `on_receive_done()` requeues the finished slice back to the tail with `parlio_rx_unit_receive_from_isr()`

This is the correct structure for minimizing transaction-boundary gaps, because the hardware should always have a next RX transaction ready before the current one ends.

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
