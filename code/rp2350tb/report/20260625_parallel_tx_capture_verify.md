# Parallel TX Logic Analyzer Verification

Date: 2026-06-25

## Setup

- Firmware: `parallel_tx_hid`, built and flashed from this project.
- Output mode: `counter16`.
- Edge mode: data changes on `tx_clk` rising edge.
- Configured `tx_clk`: 1 MHz.
- Logic analyzer: Kingst LA5016 through `sigrok-cli`.
- Data channels verified: `CH0..CH14` for `txd[0..14]`.
- Clock channel used for decode: `CH15`.

Note: the user described the clock connection as `ch16`, but the Kingst
sigrok driver exposes logic channels as `CH0..CH15` plus `PWM1/PWM2`. A probe
capture showed the 1 MHz clock on `CH15`; `PWM1` was stored as `analog17` and
was not available in the digital `logic-1-1` stream for this decode.

## Captures

- `capture/parallel_tx_counter15_20260625_162307.sr`
- `capture/parallel_tx_counter15_20260625_162307.dsl`
- `capture/parallel_tx_probe_ch0_15_20260625_162330.sr`
- `capture/parallel_tx_probe_ch0_15_20260625_162330.dsl`
- `capture/parallel_tx_probe_ch0_15_20260625_162330.verify.json`

All `.sr` captures were converted to `.dsl` using
`G:/agent_test_project/daplinkv2_hw/skill/sr_to_dsview_fast.py`.

## Result

The `CH0..CH14` low 15-bit bus was sampled 5 analyzer samples after each
`CH15` rising edge at 100 MHz sample rate.

- Checked words: 5014.
- Increment errors: 0.
- First decoded words: `0x2c4f, 0x2c50, 0x2c51, 0x2c52`.
- Last decoded words: `0x3fe1, 0x3fe2, 0x3fe3, 0x3fe4`.
- Clock rising-edge period: min 990 ns, median 1000 ns, max 1010 ns.
- Clock high median: 500 ns.
- Clock low median: 500 ns.

Low 15-bit counter output and 1 MHz clock spacing passed this capture check.
