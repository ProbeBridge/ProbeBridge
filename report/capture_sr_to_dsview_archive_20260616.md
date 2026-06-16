# Capture SR to DSView Archive - 2026-06-16

## Scope

Moved the valid PRLE-generated `.sr` waveform captures from `/tmp` into the workspace `capture/` directory and converted them to DSView `.dsl` using the project conversion script.

## Output Directory

```text
capture/la_prle_40mhz_20260616/
```

## Conversion Tool

Used the tracked script:

```text
skill/sr_to_dsview_fast.py
```

Commands:

```text
python3 skill/sr_to_dsview_fast.py \
  capture/la_prle_40mhz_20260616/hbprobe_prle_40m_uart.sr \
  -o capture/la_prle_40mhz_20260616/hbprobe_prle_40m_uart.dsl \
  --decoder uart --map rxtx=D0 --decoder-option baudrate=115200 --force

python3 skill/sr_to_dsview_fast.py \
  capture/la_prle_40mhz_20260616/hbprobe_prle_40m_pwm.sr \
  -o capture/la_prle_40mhz_20260616/hbprobe_prle_40m_pwm.dsl \
  --force
```

## Archived Files

```text
hbprobe_prle_40m_uart.sr   8.0 MiB
hbprobe_prle_40m_uart.dsl   50 KiB
hbprobe_prle_40m_pwm.sr    8.0 MiB
hbprobe_prle_40m_pwm.dsl    38 KiB
README.md
```

## Validation

`sigrok-cli --show` confirms both `.sr` files contain:

```text
Samplerate: 40000000
Channels: 16
Logic unitsize: 2
Logic sample count: 4194304
```

The generated `.dsl` files were checked as zip files and both contain:

```text
header
decoders
session
16 L-* logic channel entries
```

## Excluded Files

The SPI PRLE attempts were not archived as valid captures because they contain no logic samples:

```text
/tmp/hbprobe_prle_40m_spi.sr
/tmp/hbprobe_prle_40m_spi1m.sr
/tmp/hbprobe_prle_40m_spi_blocks.bin
/tmp/hbprobe_prle_40m_spi1m_blocks.bin
```

The root cause is documented in `report/la_40mhz_prle_real_waveform_validation_20260616.md`: the pair-u64-only PRLE encoder rejected all SPI blocks and produced no PRLE output.
