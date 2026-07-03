# HBProbe Gowin Device Programmer Gate 1 Report

Date: 2026-07-03

## Scope

Gate 1 only extracts reusable device-side JTAG primitives for the future
standalone Gowin programmer. It does not add USB file transfer, does not parse
`.fs/.bin`, and does not start SRAM or flash programming from firmware.

## Code Changes

- Added `code/hbprobe/main/hbprobe_jtag_io.h`.
- Added `code/hbprobe/main/hbprobe_jtag_io.c`.
- Added `hbprobe_jtag_io.c` to `code/hbprobe/main/CMakeLists.txt`.
- Exposed `hbprobe_dap_lock()` and `hbprobe_dap_unlock()` in
  `hbprobe_dap.[ch]` so a future programmer task can exclude concurrent
  CMSIS-DAP USB traffic while it owns the JTAG port.

## JTAG Primitive Semantics

- The new API reuses the same `DAP_config.h` pin macros as CMSIS-DAP
  `JTAG_DP.c`.
- It assumes `hbprobe_dap_jtag_connect_setup()` has already configured the
  dedicated-IO JTAG pins.
- Bit order is LSB-first, matching JTAG and the existing CMSIS-DAP sequence
  buffers.
- It provides:
  - `hbprobe_jtag_io_tap_reset()`
  - `hbprobe_jtag_io_run_idle()`
  - `hbprobe_jtag_io_shift_ir()`
  - `hbprobe_jtag_io_shift_dr()`
  - `hbprobe_jtag_io_shift_dr_zero_u64()`
- `tdi` and `tdo` buffers must not overlap.
- The low-level shift functions only protect individual timing kernels with a
  critical section. A higher-level SRAM/flash programming flow must hold
  `hbprobe_dap_lock()` across the whole transaction.

## Verification

- `git diff --check` passed for the touched files.
- Firmware build passed with:

```powershell
& G:\esp32-s3\esp-idf\export.ps1 > $null; idf.py build
```

- Build target: `esp32p4`, ESP-IDF `6.0.1`.
- Generated image: `code/hbprobe/build/hbprobe.bin`.

Existing unrelated build warnings remain in `SW_DP.c` and `main.c` for unused
debug/bench symbols. No new warning was introduced by `hbprobe_jtag_io.c`.

## Not Done In This Gate

- No firmware flashing.
- No logic-analyzer capture.
- No `.fs/.bin` USB receive path.
- No Gowin SRAM configuration command sequence.
- No embedded flash erase/program/verify sequence.

## Next Gate Proposal

Gate 2 should add a product-scoped USB command/file receive path and CRC/size
validation only. It should still not run JTAG programming until the received
payload framing and host CLI behavior are validated.
