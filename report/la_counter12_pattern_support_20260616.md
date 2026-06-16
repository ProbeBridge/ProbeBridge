# LA 12-bit Counter Pattern Support

Date: 2026-06-16

Base commit: `55ea944 la: add entropy auto capture path`

## Goal

Prepare the 12-bit counter source required for the final gap/sample-accuracy validation.

The final Task3 acceptance remains: capture the 12-bit counter and verify it passes without transition gaps. This commit only adds the firmware/host support needed to run that test once the board exits ROM/download mode.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/la_counter12_pattern_support_20260616.md`

## Implementation

Added hardware pattern kind:

- host: `--hw-kind counter12`
- firmware kind value: `5`

PARLIO TX does not accept `data_width=12` because the ESP-IDF driver requires the width to be a power of two. The implementation therefore uses:

- PARLIO TX `data_width=16`
- low 12 bits connected
- high 4 bits not connected
- full 4096-sample counter period
- payload size: `4096 * 2 = 8192` bytes

Output mapping:

| Counter bit | P4 GPIO | LA input |
|---:|---:|---:|
| D0 | GPIO26 | LA0 / GPIO39 |
| D1 | GPIO27 | LA1 / GPIO40 |
| D2 | GPIO28 | LA2 / GPIO41 |
| D3 | GPIO29 | LA3 / GPIO42 |
| D4 | GPIO30 | LA4 / GPIO43 |
| D5 | GPIO31 | LA5 / GPIO44 |
| D6 | GPIO32 | LA6 / GPIO45 |
| D7 | GPIO33 | LA7 / GPIO46 |
| D8 | GPIO20 | LA8 / GPIO47 |
| D9 | GPIO21 | LA9 / GPIO48 |
| D10 | GPIO22 | LA10 / GPIO49 |
| D11 | GPIO6 | LA11 / GPIO50 |

GPIO34, GPIO35, GPIO36, GPIO37, and GPIO38 are intentionally not used, to avoid BOOT strap interference. GPIO23 is also left free for the LA RX clock output.

## Commands

Start the 12-bit counter source:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind counter12 \
  --base-hz 10000000 \
  --quiet
```

Required jumpers:

```text
GPIO26 -> GPIO39
GPIO27 -> GPIO40
GPIO28 -> GPIO41
GPIO29 -> GPIO42
GPIO30 -> GPIO43
GPIO31 -> GPIO44
GPIO32 -> GPIO45
GPIO33 -> GPIO46
GPIO20 -> GPIO47
GPIO21 -> GPIO48
GPIO22 -> GPIO49
GPIO6  -> GPIO50
```

Expected analyzer command after a 40MS/s capture:

```bash
skill/la_counter_gap_analyze.py capture/counter12_40msps.sr \
  --channels 0,1,2,3,4,5,6,7,8,9,10,11 \
  --counter-hz 10000000
```

## Verification

Build checks:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: PASS
- `idf.py build`: PASS
- app binary size: `0x83fe0`, app partition free: `0x7c020`

Hardware test:

- Not run. The board is still not enumerating as CMSIS-DAP/LA USB device `0d28:0205`.
- Current available port is USB-Serial/JTAG ROM style `/dev/cu.usbmodem11101`.
- `LP_SYSTEM_REG_SYS_CTRL_REG` at `0x50110008` is `0x1fffc7f8`; the software force-download bit is clear.
- ROM log shows `boot:0x0 (USB_BOOT)`.
- The current jumper set includes boot strapping pins GPIO34/GPIO36/GPIO37/GPIO38 connected to LA inputs. These should be disconnected before reset; the revised `counter12` mapping avoids them.

Flash note:

- `idf.py flash` rebuilds successfully but verify fails only on app descriptor bytes: readback differs in git-version/build-time fields, not bulk code contents.
- This is tracked separately from the 12-bit counter implementation.

## Remaining Task3 Work

Once the board runs the HBProbe USB firmware again:

1. Start `counter12` at 10MHz.
2. Capture at 40MS/s using raw-buffer and/or PRLE path.
3. Convert to `.sr`.
4. Run `la_counter_gap_analyze.py` on channels 0..11.
5. Task3 passes only when transition errors and long gap counts are zero, or any remaining nonzero count is explained by known test setup limits.
