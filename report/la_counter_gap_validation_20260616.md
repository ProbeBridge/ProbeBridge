# LA Counter Gap Validation - 2026-06-16

Base commit: `1857dad la: add prle raw fallback on high entropy`

## Scope

Task 3 adds a real counter source on test IO and a repeatable host-side analyzer for capture continuity:

- GPIO26..29 output a 4-bit counter using PARLIO TX loop mode.
- Existing jumpers map GPIO26..29 -> GPIO39..42 -> LA D0..D3.
- Captures are analyzed from sigrok `.sr` files by run-length and modulo counter transition checks.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
  - Added `HBPROBE_LA_HW_PATTERN_KIND_COUNTER`.
  - Added PARLIO TX 4-bit counter source on GPIO26..29.
  - Fixed raw-memory direct payload control-read path by invalidating cache before readback.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added `la-hw-pattern-start --hw-kind counter`.
- `skill/la_counter_gap_analyze.py`
  - New `.sr` analyzer for counter transition errors, run length, and long-gap detection.

## Counter Source

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind counter --base-hz 10000000
```

Pin mapping:

| Counter bit | Output GPIO | LA input GPIO | LA channel |
|---|---:|---:|---:|
| D0 | GPIO26 | GPIO39 | D0 |
| D1 | GPIO27 | GPIO40 | D1 |
| D2 | GPIO28 | GPIO41 | D2 |
| D3 | GPIO29 | GPIO42 | D3 |

## Analyzer

Example:

```bash
skill/la_counter_gap_analyze.py capture/la_counter_gap_20260616/counter_10mhz_40msps.sr \
  --counter-hz 10000000 \
  --json-output capture/la_counter_gap_20260616/counter_10mhz_prle_analysis.json
```

The analyzer reports:

- selected channels, sample rate, analyzed sample count
- run min/avg/max
- modulo transition errors
- long runs above the expected counter period
- JSON output for later regression scripts

## Captures Before Readback Fix

| Capture | Path | Result |
|---|---|---|
| PRLE direct 10MHz counter @ 40MS/s | `capture/la_counter_gap_20260616/counter_10mhz_40msps.sr` | No long runs, but 467 transition errors |
| PRLE direct 1MHz counter @ 40MS/s | `capture/la_counter_gap_20260616/counter_1mhz_40msps.sr` | No long runs, but 90 transition errors |
| direct-PSRAM raw-buffer 10MHz counter @ 40MS/s | `capture/la_counter_gap_20260616/counter_10mhz_raw_buffer_bounded_40msps.sr` | 28 long zero runs, max 1764 samples |

The raw-buffer readback path had a real bug: `hbprobe_la_raw_mem_read_ptr()` returned direct DMA payload data to USB control reads without a memory-to-cache invalidate. The PRLE read path already did this. The patch now invalidates the cache-line-aligned readback range for both direct payload and staging buffer reads.

## Build / Flash

- Build: passed with ESP-IDF 6.2.
- Flash: passed through `/dev/cu.usbmodem11101`.

After flashing, the board remained in ESP32-P4 ROM download mode (`boot:0x7 DOWNLOAD`) because the earlier `boot-rom` vendor command sets `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT`. A direct register clear attempt wrote too broad a value to `LP_SYSTEM_REG_SYS_CTRL_REG`, after which USB disappeared. The board needs a physical reset or power cycle before the fixed readback path can be retested.

Important follow-up: do not clear the whole `LP_SYSTEM_REG_SYS_CTRL_REG`; only bit2 (`LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT`) should be cleared if using ROM `write-mem`.

## Current Conclusion

- The counter output command exists and starts successfully before the board entered ROM mode.
- The analyzer is working and catches both transition discontinuities and long captured gaps.
- The raw-buffer long zero runs are likely at least partly stale-cache readback artifacts; the firmware fix is built but not yet hardware-retested.
- PRLE direct captures did not show long idle gaps, but they still showed counter transition errors, so they are not yet a clean sample-accuracy proof.

## Next

After physical reset/power-cycle:

1. Re-run bounded raw-buffer counter capture with payload > target.
2. Re-run `la_counter_gap_analyze.py` on the fixed `.sr`.
3. If transition errors remain, capture GPIO26..29 externally with DSLogic to separate source generation from LA capture.
4. Use the same analyzer in the protocol batch tests.
