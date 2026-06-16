# LA entropy/raw fallback validation captures - 2026-06-16

Generated while validating PRLE pair RAW fallback and PSRAM-full stop behavior.

Files:
- `pwm_prle_blocks.bin` / `pwm_prle.sr`: 40MHz direct-internal-pair PRLE capture with PWM source. Low entropy, all pair channels remained WORD_RLE.
- `spi_prle_blocks.bin` / `spi_prle.sr`: 40MHz direct-internal-pair PRLE capture with SPI source. Current SPI generator is still compressible, all pair channels remained WORD_RLE.

A host-side constructed PRLE RAW-pair frame was decoded with `hbprobe_bulk.py` after adding RAW pair support; see report for the command and result.
