# LA Dedicated GPIO Dynamic Pattern Validation - 2026-06-13

## Context

Current jumper wiring:

- GPIO26 -> GPIO39, LA CH0
- GPIO27 -> GPIO40, LA CH1
- GPIO28 -> GPIO41, LA CH2
- GPIO29 -> GPIO42, LA CH3

Goal: use GPIO26..29 as a dynamic test-pattern source for the LA BitScrambler/parlio reorder path, and drive those four outputs through ESP32-P4 Dedicated GPIO when possible.

## Firmware Changes

- Added LA vendor commands:
  - `HBPROBE_REQ_LA_PATTERN_START` / `0x3A`
  - `HBPROBE_REQ_LA_PATTERN_STOP` / `0x3B`
  - `HBPROBE_REQ_LA_PATTERN_INFO` / `0x3C`
- Added pattern modes:
  - `alt-5a`: alternates `0x5` and `0xa`
  - `counter`: 4-bit counter
  - `walking`: one-hot walking bit
- Added host support in `code/hbprobe/tools/hbprobe_bulk.py`:
  - `la-pattern-start`
  - `la-pattern-stop`
  - `la-pattern-info`
  - `la-debug-pattern`
- Added dynamic pattern checking after LA debug capture. The checker validates that every decoded sample is in the allowed set and that at least two states were captured.
- Added pattern diagnostics in `la-pattern-info`:
  - `dedicated_enabled`
  - `dedicated_out_mask`
  - `dedicated_out_offset`
  - `dedicated_init_err`

## Dedicated GPIO Handling

ESP32-P4 Dedicated GPIO channels are a per-CPU CSR resource. Two implementation details matter:

1. The existing SWD Dedicated GPIO bundle can reserve the same CPU dedicated output channels.
2. A dedicated GPIO bundle created on one CPU must be written from the same CPU core. Writing `CSR_GPIO_OUT_USER` from another core updates that core's CSR state, not the physical output bundle created on the original core.

Final implementation:

- SWD Dedicated GPIO now has `hbprobe_dedicated_io_release()`.
- Switching SWD I/O mode away from dedicated releases the SWD dedicated bundle.
- `la-pattern-start` first switches SWD I/O mode to GPIO-only, then tries to allocate a 4-bit dedicated output bundle for GPIO26..29.
- If the dedicated bundle is available with `out_mask=0x0f` and `out_offset=0`, pattern output uses one CSR write:
  - `dedic_gpio_cpu_ll_write_all(value)`
- If dedicated allocation fails, the code falls back to an APB GPIO whole-register update.
- Dedicated pattern output runs in a FreeRTOS task pinned to the USB-control-request core. This keeps CSR writes on the same core that created the bundle.
- The pattern task runs at low priority and yields, avoiding TinyUSB starvation.
- `la-loopback-set` stops any active pattern task before driving static GPIO output.

## Issues Found And Fixed

- Sequential `gpio_set_level()` caused transitional values during `0x5 <-> 0xa`; LA captured illegal intermediate values such as `0x6`.
  - Fixed by using whole-register APB fallback, and later by using a dedicated GPIO CSR write when available.
- Initial dedicated implementation created the bundle successfully but updated it from an `esp_timer` callback that could run on a different CPU core.
  - Symptom: `step` increased but LA captured only one state.
  - Fixed by replacing the dedicated path timer with a pinned task.
- A high-priority busy pattern task starved USB control transfers.
  - Symptom: EP0 vendor commands timed out and manual ROM entry was required.
  - Fixed by lowering task priority and yielding periodically.

## Verification

Build:

- `idf.py build` passed.
- Final image size: `0xb8590`.

Flash:

- Flashed successfully on `/dev/cu.usbmodem11301`.

Dynamic pattern validation, LA sample rate 1 MHz, compare mask `0x000f`:

- `alt-5a` at 10 kHz:
  - `dedicated_enabled=1`
  - `dedicated_out_mask=15`
  - `dedicated_out_offset=0`
  - `dedicated_init_err=0`
  - decoded 1024 samples
  - seen states: `[5, 10]`
  - result: OK
- `alt-5a` at 50 kHz:
  - `dedicated_enabled=1`
  - decoded 1024 samples
  - seen states: `[5, 10]`
  - result: OK
- `counter` at 10 kHz:
  - `dedicated_enabled=1`
  - decoded 1024 samples
  - result: OK
- `walking` at 10 kHz:
  - `dedicated_enabled=1`
  - decoded 1024 samples
  - seen states: `[1, 2, 4, 8]`
  - result: OK

Static loopback after dynamic pattern:

- `la-loopback-set --loopback-mask 0x5`
- `la-debug-reorder --sample-rate-hz 1000000 --expected-static-mask 0x0005 --compare-mask 0x000f`
- decoded 1024 samples
- result: OK

## Notes

- Current pattern frequency is capped at 50 kHz because this is only a LA reorder validation source, not a maximum-speed GPIO benchmark.
- For true GPIO maximum-rate measurements, add a separate IRAM tight-loop benchmark command instead of using the FreeRTOS/yielding pattern task.
- The LA pattern source currently consumes the same Dedicated GPIO channel class as SWD dedicated mode; running LA pattern intentionally forces SWD I/O back to GPIO-only.
