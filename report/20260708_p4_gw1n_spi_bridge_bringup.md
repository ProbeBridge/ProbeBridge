# P4 to GW1N SPI bridge bring-up, 2026-07-08

## Scope

This report records the ESP32-P4 side changes and validation for using HBProbe as
a USB-to-SPI bridge to the GW1N-LV4B FPGA SPI slave probe. It also records the
JTAG pins used by `openocd-hb` for Gowin SRAM programming.

## Wiring

P4 JTAG pins used by CMSIS-DAP/OpenOCD:

| P4 GPIO | Function |
| --- | --- |
| IO42 | TCK |
| IO41 | TDI |
| IO40 | TDO |
| IO43 | TMS |

P4 SPI bridge pins to FPGA LQ144 pins:

| P4 GPIO | FPGA pin | Function |
| --- | --- | --- |
| IO48 | pin 3 | CS_N |
| IO47 | pin 6 | SCK |
| IO46 | pin 8 | MOSI |
| IO45 | pin 10 | MISO |
| IO44 | pin 12 | IRQ |

DSLogic U2Pro16 wiring used for validation:

| DSLogic channel | P4 GPIO | Function |
| --- | --- | --- |
| CH0 | IO42 | TCK |
| CH1 | IO41 | TDI |
| CH2 | IO40 | TDO |
| CH3 | IO43 | TMS |
| CH4 | IO44 | IRQ |
| CH5 | IO45 | MISO |
| CH6 | IO46 | MOSI |
| CH7 | IO47 | SCK |
| CH8 | IO48 | CS_N |

## Code changes

Relevant files in this repository:

- `code/hbprobe/main/cmsis_dap/DAP_config.h`
  - Moved JTAG pins to IO42/IO41/IO40/IO43 for TCK/TDI/TDO/TMS.
  - Added `hbprobe_gpio_low_mask()` so GPIO numbers above 31 do not create
    invalid low-word bit shifts.
- `code/hbprobe/main/hbprobe_fpga_spi.h`
  - Defined the FPGA SPI bridge pin map as CS=IO48, SCK=IO47, MOSI=IO46,
    MISO=IO45, IRQ=IO44.
- `code/hbprobe/main/hbprobe_fpga_spi.c`
  - Uses the public pin definitions from `hbprobe_fpga_spi.h`.
- `code/hbprobe/tools/hbprobe_fpga_spi.py`
  - Updated status output to show the corrected DSLogic channel map.
- `skill/capture_dslogic_u2pro16.py`
  - Added Windows `.exe` helper lookup, DSView resource directory argument,
    and MSYS2 runtime PATH setup.
- `skill/program_gowin_gw1n_ram_openocd.py`
  - Added a cross-platform Python helper for Gowin GW1N SRAM configuration
    through `openocd-hb`.

## Tools and commands

OpenOCD:

- Repository: `D:\hbpn\openocd-hb`
- Installed OpenOCD binary:
  `D:\hbpn\openocd-hb\install\bin\openocd.exe`
- Installed script directory:
  `D:\hbpn\openocd-hb\install\share\openocd\scripts`

FPGA SRAM configuration command:

```powershell
python skill\program_gowin_gw1n_ram_openocd.py `
  D:\hbpn\gw1nlv4qn88_frontend\impl\pnr\fpga_spi_slave_lq144_probe.fs
```

The final programmed FPGA image reported:

- JTAG IDCODE: `0x1100381b`
- Final SRAM status: `0x0001f020`
- Final user code: `0x00006e81`

P4 firmware build and flash:

```powershell
& D:\hbpn\esp-idf\export.ps1
idf.py build
idf.py -p COM4 flash
```

The ESP32-P4 flashed through the built-in USB Serial/JTAG interface on `COM4`.

SPI bridge validation commands:

```powershell
python code\hbprobe\tools\hbprobe_fpga_spi.py status
python code\hbprobe\tools\hbprobe_fpga_spi.py read 0 --repeat 3 --gap-ms 10
python code\hbprobe\tools\hbprobe_fpga_spi.py read 1
python code\hbprobe\tools\hbprobe_fpga_spi.py read 2
python code\hbprobe\tools\hbprobe_fpga_spi.py write 2 0x3c
python code\hbprobe\tools\hbprobe_fpga_spi.py write 0xA7 0xC9
python code\hbprobe\tools\hbprobe_fpga_spi.py read 3
python code\hbprobe\tools\hbprobe_fpga_spi.py read 9
```

Observed results:

| Operation | Result |
| --- | --- |
| read `0x00000000` | `0xa5` |
| read `0x00000001` | `0x01` |
| read `0x00000002` initial | `0x5a` |
| write/readback `0x00000002 = 0x3c` | pass |
| write/readback `0x000000a7 = 0xc9` | pass |
| read write count register `0x00000003` | `0x02` |
| read error count register `0x00000009` | `0x00` |

## DSLogic validation

Capture command:

```powershell
python skill\capture_dslogic_u2pro16.py `
  --samplerate 20MHz `
  --samples 20000000 `
  --channels 4-8 `
  --out D:\hbpn\probebridge\capture\ds_p4_io44_48_spi_read0_corrected_pinmap_20m_20m.sr `
  --threshold 1.8
```

Capture output:

- Sigrok file:
  `D:\hbpn\probebridge\capture\ds_p4_io44_48_spi_read0_corrected_pinmap_20m_20m.sr`
- DSView file:
  `D:\hbpn\probebridge\capture\ds_p4_io44_48_spi_read0_corrected_pinmap_20m_20m.dsl`
- Sample rate: 20 MHz
- Samples: 19,999,744
- Channels: CH4..CH8

Decoded transaction:

| Channel | Signal | Decoded activity |
| --- | --- | --- |
| CH8 | CS_N | Low window of 49.0 us |
| CH7 | SCK | 48 rising edges |
| CH6 | MOSI | `03 00 00 00 00 00` |
| CH5 | MISO | `80 00 00 00 00 a5` |
| CH4 | IRQ | Toggles at transaction end |

The actual register read value is the sixth MISO byte, `0xa5`. The leading
`0x80` is caused by MISO being idle-high before the slave response byte.

## Skill directory cleanup

The worktree already had many deleted generated diagnostic artifacts under
`skill/`, mostly OpenOCD logs, benchmark result JSON files, and temporary
readback/pattern binaries from previous H750/L452/SWD experiments. Per cleanup
request, these removed files are included in the repository change so the Git
index no longer tracks those stale artifacts.

The active scripts kept or added for this bring-up are:

- `skill/capture_dslogic_u2pro16.py`
- `skill/program_gowin_gw1n_ram_openocd.py`

## Current status

The corrected P4 pin map is functional. FPGA register reads and writes succeed,
and DSLogic confirms the expected physical signal order on P4 IO44..IO48.
