# Parallel TX Full-Period Decode and SI Update

Date: 2026-06-25

## Requested Clarifications

Decoder terminology is now explicit:

- `data_change_edge`: firmware setting, the `tx_clk` edge where PIO changes
  data.
- `sample_edge`: sigrok/DSView parallel decoder `clock_edge`, the edge used to
  sample data.

For stable decode, these are opposite edges:

| data_change_edge | sample_edge |
| --- | --- |
| rising | falling |
| falling | rising |

## DSL Decoder Configuration

The DSView `.dsl` converter path now embeds one `parallel` decoder instead of
the incorrect automatic SWD decoder.

For `parallel_tx_falling_10mhz.dsl`, the embedded decoder is:

- decoder: `parallel`
- `clk`: `CH15`
- `d0..d13`: `CH0..CH13`
- `clock_edge`: `rising`
- `endianness`: `little`

The regenerated DSL is:

```text
capture/parallel_tx_low_speed_disconnected_20260625/parallel_tx_falling_10mhz.dsl
```

## Sigrok Parallel Decode

This local sigrok `parallel` decoder crashes on a single 14-bit instance because
its binary output path tries to emit values larger than one byte. For CLI
verification only, the script runs two sigrok parallel decoders:

- low half: `D0..D7`
- high half: `D8..D13`

The script then combines the halves into one 14-bit word stream and checks the
counter sequence. DSView DSL still embeds one D0..D13 parallel decoder.

Short-window falling 10 MHz result after alignment:

- used words: 5431
- skipped boundary rows: 1
- increment errors: 0
- counter errors: 0

Evidence:

```text
capture/parallel_tx_low_speed_disconnected_20260625/parallel_tx_falling_10mhz.parallel_decode.json
capture/parallel_tx_low_speed_disconnected_20260625/parallel_tx_falling_10mhz.parallel_decode.csv
```

## Full Counter Period Requirement

Capture scripts now support:

```text
--counter-period-words 65536
```

This computes logic-analyzer sample count from:

```text
counter_period_words * samplerate / tx_clk
```

and compensates for sigrok pre-trigger `captureratio`, so the post-trigger
window covers the full requested counter word count.

## Full64K Finding Before Firmware Reflash

A full-period falling 10 MHz capture was taken with the previously flashed
firmware:

```text
capture/parallel_tx_falling_10mhz_full64k_20260625
```

The long capture exposed a block-boundary issue:

- first 32768 words decode correctly
- a large no-clock gap appears at the DMA block boundary
- this violates the continuous, evenly-spaced `tx_clk` requirement

Root cause: the previous firmware filled the next DMA block inside the DMA IRQ,
so PIO could run out of FIFO data while the CPU refilled the 32768-word buffer.

## Firmware Fix Prepared

The firmware now prepares a finite 64K burst as two prefilled DMA blocks:

- DMA channel 0 sends buffer 0
- DMA channel 0 chains directly to DMA channel 1
- DMA channel 1 sends buffer 1
- marker is lowered only after both DMA channels complete and PIO FIFO drains

This avoids CPU refill work at the 32768-word boundary for a full counter16
period.

The burst length is clamped to `2 * PARALLEL_TX_BUFFER_WORDS`, currently 65536
words.

## SI Drive Strength Update

Parallel TX pads now explicitly use lower drive strength:

```c
#define PARALLEL_TX_DRIVE_STRENGTH GPIO_DRIVE_STRENGTH_2MA
```

This is applied to:

- `GP0..GP15`
- `GP22`
- `GP28`

Reason: stronger drive can worsen ringing and crosstalk on a high-speed parallel
interface. If 2 mA is too slow for a specific fixture, this can be raised with
the compile-time macro instead of silently relying on defaults.

## Verification Status

- Build passed after the firmware changes.
- The board was manually reset to bootrom and flashed with the rebuilt UF2.
- Full64K falling 10 MHz was recaptured after the dual-DMA fix.

Post-fix evidence:

```text
capture/parallel_tx_falling_10mhz_full64k_after_dma2_20260625
```

Results:

- `data_change_edge`: falling
- `sample_edge`: rising
- checked words by waveform verifier: 65536
- increment errors: 0
- counter errors: 0
- sigrok parallel decode used words: 65536
- sigrok parallel decode errors: 0
- measured `tx_clk`: 9998727.6 Hz
- clock period samples min/median/max: 47 / 50 / 53 at 500 MHz sample rate

The previous 32768-word block-boundary gap is no longer present in this capture.
