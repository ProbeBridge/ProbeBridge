# P4 Testbench Default Counter16 Source - 2026-06-19

## Scope

Make the second ESP32-P4 PARLIO TX testbench board immediately useful as a
stable low-speed HB LA input source, and record the macOS workflow command so
future work does not depend on hand-written port commands.

## Changes

- `code/esp32p4_tb/main/esp32p4_tb.c`
  - Added boot default:
    - pattern: `counter16`
    - PARLIO TX clock/sample rate: `10,000,000 Hz`
  - Serial commands remain available to override or stop the pattern.
- `code/esp32p4_tb/README.md`
  - Documented the default boot pattern.
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
  - Added `tb-flash-current`.
  - The command resolves the TX testbench board by USB serial, builds
    `code/esp32p4_tb`, flashes it, then queries `status`.
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
  - Documented `tb-flash-current`.
  - Documented that the current testbench firmware starts 10MHz `counter16`
    automatically.

## Validation

- Built with ESP-IDF:
  - command: source `/Users/franklong/esp/esp-idf/export.sh`, then
    `idf.py build` in `code/esp32p4_tb`
  - result: passed
- Flashed TX testbench on serial-bound port:
  - port: `/dev/cu.usbmodem11401`
  - USB serial: `30:ED:A0:E3:10:EF`
  - result: passed
- Queried status through workflow:
  - `pattern=counter16`
  - `frequency_hz=10000000`
  - `payload_bytes=131072`
  - `tx_clk_gpio=17`
  - `last_error=0`
  - `internal_largest=385024`

## Notes

- HBProbe main board remained on serial `30:ED:A0:E3:49:09`.
- The workflow still avoids guessing `/dev/cu.usbmodem*` numbering.
- This provides a persistent low-speed 16-bit counter source for HBView device
  option and waveform sanity tests.
