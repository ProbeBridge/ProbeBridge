# SWD Hot Code IRAM Mask

Date: 2026-06-15

## Goal

Temporarily move the oversized `SW_DP.c` hot transfer kernels out of IRAM so the current ESP32-P4 firmware can link while LA internal RAM allocation is being tuned.

## Change

- Added `HBPROBE_SWD_HOT_CODE_IRAM` in `code/hbprobe/main/cmsis_dap/SW_DP.c`.
- Default is `0`.
- Replaced direct `IRAM_ATTR` on SWD trace helpers, SWJ/SWD sequence functions, and SWD transfer kernels with `HBPROBE_SWD_HOT_ATTR`.
- Functionality is kept compiled; code is placed in flash by default.
- Setting `HBPROBE_SWD_HOT_CODE_IRAM=1` restores the previous IRAM placement for high-speed SWD timing work.

## RAM Result

Current build after the change:

| Section | Size |
| --- | ---: |
| `.iram0.text` | 86,558 B / 84.5 KiB |
| `.dram0.data` | 82,674 B / 80.7 KiB |
| `.dram0.bss` | 6,752 B / 6.6 KiB |
| `.dram1.bss` | 167,384 B / 163.5 KiB |
| high-SRAM static free before heap | 225,832 B / 220.5 KiB |

Before this mask, `SW_DP.c.obj` contributed about 88 KiB of RAM-resident code and the link failed with a low-SRAM `.sdata` placement error. After the mask, `SW_DP.c` transfer code appears under flash `.text`, and the project links.

## Build

Command:

```sh
. /Users/franklong/esp/esp-idf/export.sh >/tmp/hbprobe_idf_export.log && idf.py build
```

Result: pass.

## Notes

- This is a temporary RAM pressure relief patch.
- Dedicated GPIO SWD and SPI-assist code still exists, but the fastest timing-sensitive kernels are no longer guaranteed IRAM-resident.
- Re-enable the macro after pruning benchmark/test code and deciding which SWD kernels genuinely need IRAM.
