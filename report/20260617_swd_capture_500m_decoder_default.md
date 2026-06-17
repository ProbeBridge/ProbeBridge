# SWD Capture 500MHz And DSView Decoder Default - 2026-06-17

## Request

Make SWD capture use 500 MHz sampling, and make DSView `.dsl` conversion include decoder settings by default so DSView can auto-decode after opening the file.

## Script Changes

- `skill/capture_h750_swd.py`
  - Default `--samplerate` changed from `80MHz` to `500MHz`.
  - Default `.dsl` conversion now embeds SWD decoder settings when CH8 and CH9 are present.
  - Added `--no-dsl-decoder` to disable this behavior for special cases.
- `skill/sr_to_dsview_fast.py`
  - Direct conversion now auto-embeds the SWD decoder when the source capture contains CH8 and CH9.
  - Default mapping:
    - `swclk = CH9`
    - `swdio = CH8`
  - Added `--no-default-decoders` to disable auto decoder embedding.

## Verification

500 MHz capture command:

```text
python skill\capture_h750_swd.py --driver kingst-la2016:conn=1.20 --name swd_dedicated_10m_500m_decoder_20260617 --output-dir skill\captures --threshold 1.4-1.4 --channels CH8,CH9,CH11 --trigger CH9=r --arm-delay 1.0 --capture-timeout 120 --stimulus "python skill\benchmark_h750_ram_openocd.py 10000 --length 0x1000 --work-dir skill\h750_ram_rw_10000k_dedicated_500m_decoder_20260617" --allow-stimulus-fail
```

OpenOCD stimulus result:

- Requested SWD clock: `10000 kHz`
- Actual OpenOCD clock: `10000 kHz`
- DPIDR: `0x6ba02477`
- RAM region: `0x24000000`, length `0x1000`
- Write: `0.588 MB/s`
- Read: `0.679 MB/s`
- Verify: PASS
- Result JSON: `skill/h750_ram_rw_10000k_dedicated_500m_decoder_20260617/result.json`

Capture artifacts:

- SR: `skill/captures/swd_dedicated_10m_500m_decoder_20260617_20260617_100131.sr`
- DSView: `skill/captures/swd_dedicated_10m_500m_decoder_20260617_20260617_100131.dsl`
- Sigrok SWD text: `skill/captures/swd_dedicated_10m_500m_decoder_20260617_20260617_100131.swd.txt`

Conversion output:

```text
Sample count: 10000640
Channels: CH8, CH9, CH11
Embedded decoders: 1
```

Decoder JSON embedded in `.dsl`:

```json
[
  {
    "id": "swd",
    "channel": [
      {"swclk": 1},
      {"swdio": 0}
    ],
    "options": {"strict_start": "no"},
    "version": 2,
    "label": "SWD",
    "stacked decoders": [],
    "view_index": 0,
    "show": {"swd": true}
  }
]
```

CH8/CH9/CH11 channel order in this `.dsl` is:

- channel index 0 = CH8 = SWDIO
- channel index 1 = CH9 = SWCLK
- channel index 2 = CH11 = NRST

## Notes

- The 500 MHz capture improves SWDIO stability around SWCLK rising in the script output from the previous 80 MHz capture.
- The current generic timing analyzer still reports narrow-low SWCLK duty and some invalid ACK classes, so this report only verifies capture/conversion defaults and OpenOCD functional pass. Detailed SWD timing cleanup remains in the dedicated IO SWD gated plan.
