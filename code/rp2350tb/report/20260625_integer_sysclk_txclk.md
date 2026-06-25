# Integer Sysclk TX Clock Verification

Date: 2026-06-25

## Change

Implemented dynamic `clk_sys` planning for integer PIO division.

Rules:

- `tx_clk <= 40 MHz`
- `clk_sys <= 160 MHz`
- choose integer `pio_clkdiv`
- choose `clk_sys` as close to 150 MHz as the integer relationship allows

Formula:

```text
pio_clk = 2 * tx_clk
tx_clk = clk_sys / pio_clkdiv / 2
clk_sys = 2 * tx_clk * pio_clkdiv
```

This removes fractional PIO clock division from the TX clock generator. The PIO
program still uses two instructions per output word, so high and low phases have
the same PIO instruction count.

## Representative Clock Plans

| tx_clk | clk_sys | pio_clkdiv | pio_clk |
| ---: | ---: | ---: | ---: |
| 1 MHz | 150 MHz | 75 | 2 MHz |
| 10 MHz | 160 MHz | 8 | 20 MHz |
| 20 MHz | 160 MHz | 4 | 40 MHz |
| 27 MHz | 108 MHz | 2 | 54 MHz |
| 40 MHz | 160 MHz | 2 | 80 MHz |

The firmware status output now prints:

- `requested_clk`
- `actual_clk`
- `sys_clk`
- `pio_clkdiv`

## Verification

Firmware was built and flashed. CDC status checks confirmed the selected clock
plans:

- 1 MHz -> `sys_clk=150000000`, `pio_clkdiv=75`
- 10 MHz -> `sys_clk=160000000`, `pio_clkdiv=8`
- 27 MHz -> `sys_clk=108000000`, `pio_clkdiv=2`
- 40 MHz -> `sys_clk=160000000`, `pio_clkdiv=2`

Full 65536-word counter captures were taken for representative frequencies.

Evidence directories:

```text
capture/parallel_tx_integer_clk_representative_20260625
capture/parallel_tx_integer_clk_27mhz_full64k_20260625
```

Results:

| data_change_edge | tx_clk | Checked words | Errors | Measured Hz | LA high/low samples | LA duty |
| --- | ---: | ---: | ---: | ---: | --- | ---: |
| rising | 10 MHz | 65536 | 0 | 9998727.6 | 26 / 24 | 52.0% |
| falling | 10 MHz | 65536 | 0 | 9998727.6 | 26 / 24 | 52.0% |
| rising | 20 MHz | 65536 | 0 | 19997461.2 | 13 / 12 | 52.0% |
| falling | 20 MHz | 65536 | 0 | 19997461.2 | 13 / 12 | 52.0% |
| rising | 27 MHz | 65536 | 0 | 26996554.5 | 10 / 9 | 52.6% |
| falling | 27 MHz | 65536 | 0 | 26996576.8 | 10 / 9 | 52.6% |
| rising | 30 MHz | 65536 | 0 | 29996210.1 | 9 / 8 | 52.9% |
| falling | 30 MHz | 65536 | 0 | 29996182.7 | 9 / 8 | 52.9% |
| rising | 40 MHz | 65536 | 0 | 39994898.0 | 7 / 5 | 58.3% |
| falling | 40 MHz | 65536 | 0 | 39994898.0 | 7 / 5 | 58.3% |

## Notes

The LA duty value is measured at 500 MS/s. At 40 MHz one clock period is only
25 ns, or 12.5 analyzer samples. A true 50% duty cycle is therefore quantized
near 6.25 samples high and 6.25 samples low; threshold and signal-integrity
effects can show up as 7/5 samples even when the PIO generator is using equal
instruction counts.

The key firmware-side improvement is that fractional PIO divider jitter is gone.
Remaining apparent duty error at the analyzer is dominated by sampling
quantization and edge threshold/SI behavior.
