# LA PRLE 40MHz Captures - 2026-06-16

These captures were generated from the PRLE USB stream host decoder and converted with:

```text
python3 skill/sr_to_dsview_fast.py <input.sr> -o <output.dsl>
```

## Files

| File | Description |
| --- | --- |
| `hbprobe_prle_40m_uart.sr` | 40MHz 16-channel sigrok capture, PRLE decoded from UART waveform |
| `hbprobe_prle_40m_uart.dsl` | DSView conversion of the UART capture, with UART decoder preset on D0 at 115200 baud |
| `hbprobe_prle_40m_pwm.sr` | 40MHz 16-channel sigrok capture, PRLE decoded from PWM/divider waveform |
| `hbprobe_prle_40m_pwm.dsl` | DSView conversion of the PWM capture, no protocol decoder preset |

## Validation

Both `.sr` files report:

```text
Samplerate: 40000000
Channels: 16
Logic unitsize: 2
Logic sample count: 4194304
```

Both `.dsl` files contain:

```text
header
decoders
session
16 logic channel entries
```

## Notes

The SPI PRLE attempts were not archived as valid waveform captures because the generated files had zero logic samples:

```text
/tmp/hbprobe_prle_40m_spi.sr      611 bytes, metadata only
/tmp/hbprobe_prle_40m_spi1m.sr    611 bytes, metadata only
/tmp/hbprobe_prle_40m_spi_blocks.bin   0 bytes
/tmp/hbprobe_prle_40m_spi1m_blocks.bin 0 bytes
```

The SPI failure was caused by current pair-u64-only PRLE encoder rejecting all blocks (`encode_overflow=256`) before any PRLE block was written.
