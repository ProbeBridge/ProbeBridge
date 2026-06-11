# QSPI SCT64 capture automation report

Date: 2026-06-11 11:11

## Goal

Continue moving the ESP32-P4 GP-SPI2 QSPI SCT test toward the LA capture target and add the waveform checking script to the git repository.

Bench convention for automated captures:

- CH1: GPIO48 MARKER, trigger on rising edge
- CH3: GPIO32 SCK, 80 MHz clock under test

## Firmware Update

- Increased raw SCT ring from 16 segments to 64 segments.
- Kept each raw SCT segment at 4092 bytes so each segment maps to one RX DMA descriptor.
- Added a real RX DMA ring buffer:
  - previous test reused one 4092-byte buffer for all RX descriptors
  - current test allocates `64 * 4092` bytes, one unique DMA buffer per segment
- Pin map, 80 MHz clock, marker behavior, and QSPI line mode are unchanged.

## Runtime Verification

Build succeeded with ESP-IDF.

The firmware was flashed to COM23 successfully.

Serial status after flash:

- `mode=single_80mhz result=ESP_OK`
- `mode=raw_ring_80mhz segment_bytes=4092 ring_segments=64`
- `rx_desc=64`
- `cmd_usr=1`
- `seg_done=0`
- `magic_err=0`
- `in_full=0`
- `out_empty=0`
- `trans_done=0`
- stable for 10 seconds

## Script Updates

Added `skill/capture_qspi_sct_clock.py`.

Default behavior:

- uses Kingst LA5016 through `sigrok-cli`
- captures `CH1,CH3`
- triggers on `CH1=r`
- analyzes `CH3`
- expected frequency defaults to 80 MHz
- saves `.sr`, `.json`, and `.stats.txt`
- supports reset modes:
  - `manual`: arm capture and wait for manual board reset
  - `none`: just arm and wait
  - `esptool`: use ESP-IDF esptool reset flow
  - `command`: run a custom reset command

Updated `skill/waveform_stats.py`.

- Added direct `.sr` support through `sigrok-cli -O csv:time=true:label=channel`.
- Added `--signal CHx` selection.
- Handles sigrok CSV comment headers.
- Treats sigrok `.sr` time values as ns.

Validation performed:

- `python -m py_compile skill\waveform_stats.py skill\capture_qspi_sct_clock.py`
- `python skill\capture_qspi_sct_clock.py --help`
- `python skill\waveform_stats.py --help`

## Usage

Manual reset flow:

```powershell
python skill\capture_qspi_sct_clock.py --reset manual
```

After the script prints that capture is armed, press/reset the ESP32-P4. The script will trigger on CH1 rising edge and analyze CH3.

Existing capture analysis:

```powershell
python skill\waveform_stats.py capture\qspi_sct\your_capture.sr 80 --signal CH3
```

## Notes

The previous automatic reset attempts did not generate the expected CH1 trigger in my run. Manual reset is therefore kept as the default for now, matching the confirmed working bench process.
