# LA RX clock output on IO26

Date: 2026-06-14

Base commit: `e90e2e2 parlio: allocate rx mount config on heap`

## History Check

RX clock output was previously implemented in the June 10 minimal PARLIO test firmware, not in the current production LA module.

Relevant commits:

- `56a6850 Restore PARLIO RX 40MHz continuous clock test`
- `591c530 Switch PARLIO RX clkout test to infinite partial mode`
- `77003ac Force GPIO48 matrix output for PARLIO RX clk debug`

That historical test used:

- `CLK_OUT = GPIO48`
- `clk_out_gpio_num = GPIO48`
- `partial_rx_en = 1`
- a single infinite `parlio_rx_unit_receive(...)`
- no `receive_from_isr` rearm
- a forced GPIO matrix output helper:
  - route `PARLIO_RX_CLK_PAD_OUT_IDX`
  - set `GPIO.func_out_sel_cfg[gpio].oen_sel = 1`
  - force GPIO output enable

The important lesson is that simply setting `clk_out_gpio_num` was not the whole validated path. The working diagnostic also forced the GPIO matrix output enable after RX had started.

## Current Implementation

Files changed:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

Firmware changes:

- Added `HBPROBE_LA_RX_CLK_OUT_GPIO = GPIO_NUM_26`.
- Set PARLIO RX `.clk_out_gpio_num = HBPROBE_LA_RX_CLK_OUT_GPIO`.
- Added `hbprobe_la_force_rx_clk_output()`:
  - resets IO26
  - sets floating pull and high drive
  - routes `PARLIO_RX_CLK_PAD_OUT_IDX` to IO26
  - forces `GPIO.func_out_sel_cfg[26].oen_sel = 1`
  - enables output through `GPIO.enable_w1ts`
- Calls the force helper after `parlio_rx_unit_receive()` succeeds in:
  - normal LA streaming start
  - LA RX benchmark/raw-memory start path

Host tool changes:

- Added:

```bash
hbprobe_bulk.py la-rx-start --sample-rate <hz>
```

This is a narrow alias around the existing count-only PARLIO RX benchmark vendor command. It starts PARLIO RX + BitScrambler, counts partial callbacks, does not encode, and does not stream LA data over USB.

Stop with:

```bash
hbprobe_bulk.py la-stop
```

## Pin Conflict Note

IO26 was previously part of the GPIO26..29 test pattern generator path. With this patch, IO26 is the PARLIO RX sample clock output while LA RX is active.

Therefore `la-capture-pattern` is no longer a clean regression test if it expects GPIO26 as a pattern source. Use a different pattern source or avoid pattern mode while probing RX clock on IO26.

## Build and Flash

- `idf.py build`: PASS
- `idf.py -p /dev/cu.usbmodem11101 flash`: PASS
- App size: `0xb2d10`

## Runtime Test

Command:

```bash
hbprobe_bulk.py la-rx-start --sample-rate 10000000 --quiet
```

Observed status:

- `state=1`
- `active=1`
- `bench_mode=1`
- `sample_rate_hz=10000000`
- `rx_overflow=0`
- partial callbacks and bytes were increasing

Then stopped with:

```bash
hbprobe_bulk.py la-stop
```

Final count-only status:

- `active=0`
- `partial_callback_count=63182`
- `partial_bytes_total=129396729`
- `partial_bytes_per_sec` about `19.8 MB/s`
- `rx_overflow=0`

## Streaming Smoke Test

Command:

```bash
hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 0.3 --quiet
```

Result:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- observed PC throughput about `11.17 MB/s`

## Remaining Verification

Firmware-side RX start and counters are verified. Physical IO26 waveform observation still needs logic analyzer confirmation by probing IO26 while `la-rx-start` is active.

Expected command for probing:

```bash
hbprobe_bulk.py la-rx-start --sample-rate 10000000 --quiet
```

Expected IO26 signal: PARLIO RX sample clock at the requested sample rate.
