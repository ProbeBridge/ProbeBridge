# High 14-bit Parallel TX Verification

Date: 2026-06-26

## Wiring

- CH0: tx_clk, RP2350 IO22
- CH1: marker, RP2350 IO28
- CH2..CH15: txd[2]..txd[15]

## Method

- Firmware mode: counter16 finite burst
- Burst length: 65536 words
- Logic analyzer sample rate: 500 MHz
- Trigger: CH1 rising marker
- Verified data expression: `(counter16 >> 2) & 0x3fff`
- Script mapping: `--data-first-bit 2 --data-channels CH2,CH3,CH4,CH5,CH6,CH7,CH8,CH9,CH10,CH11,CH12,CH13,CH14,CH15`
- Data-change edge is the firmware edge where PIO changes data.
- Sample edge is the sigrok/DSView parallel decoder `clock_edge`, set to the opposite edge for stable sampling.

The capture script now decouples logic-analyzer channel numbering from TXD bit numbering, so the same verifier can check TXD2..TXD15 while decoding them as parallel d0..d13.

## Results

Capture directory:

`capture/parallel_tx_high14_integer_clk_representative_20260626`

| TX clk | Data-change edge | Sample edge | Checked words | Script errors | Sigrok parallel errors |
| ---: | --- | --- | ---: | ---: | ---: |
| 10 MHz | rising | falling | 65536 | 0 | 0 |
| 20 MHz | rising | falling | 65536 | 0 | 0 |
| 30 MHz | rising | falling | 65536 | 0 | 0 |
| 40 MHz | rising | falling | 65536 | 0 | 0 |
| 10 MHz | falling | rising | 65536 | 0 | 0 |
| 20 MHz | falling | rising | 65536 | 0 | 0 |
| 30 MHz | falling | rising | 65536 | 0 | 0 |
| 40 MHz | falling | rising | 65536 | 0 | 0 |

Representative decoded first words for rising 10 MHz:

`0000 0000 0000 0000 0001 0001 0001 0001 0002 0002 0002 0002 0003 0003 0003 0003`

This matches TXD2..TXD15 carrying the upper 14 visible bits of counter16.

## Evidence

- `.sr` files: raw sigrok captures for every frequency/edge case.
- `.dsl` files: DSView-openable converted captures with embedded parallel decoder.
- `.verify.json`: script-level edge sampling and counter verification.
- `.parallel_decode.json` / `.parallel_decode.csv`: sigrok parallel decoder output and verification.
- `summary.md`: all 8 cases passed.

The DSL decoder for this wiring embeds `clk=CH0`, `d0..d13=CH2..CH15`, label `Parallel TXD2-TXD15`, and the decoder `clock_edge` equal to the sample edge listed above.
