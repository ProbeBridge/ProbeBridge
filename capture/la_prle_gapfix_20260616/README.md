# PRLE Startup Gap Fix Capture - 2026-06-16

This directory contains the 40MHz PWM PRLE capture after adding a direct DMA
payload warmup pass.

Files:

- `hbprobe_prle_40m_pwm_gapfix.sr`: sigrok capture
- `hbprobe_prle_40m_pwm_gapfix.dsl`: DSView-compatible conversion

Result:

- 40MHz sample rate
- 16 channels
- 2,097,152 decoded samples
- D0..D3 startup blank spans >= 100 samples in the first 300,000 samples: 0
- PRLE status: raw_overflow=0, encode_overflow=0, psram_overflow=0

The direct path intentionally observes one extra 196608-byte DMA payload ring
before encoding. This discards startup stale data while keeping the encoded raw
target length at 4MiB.
