# LA hardware pattern, sigrok export, and PSRAM dual-EP notes

Date: 2026-06-16
Base commit: `1a1a754 la: benchmark zero-copy pair rle to psram`

## Scope

This patch keeps both RLE benchmark directions available for later USB integration:

- `pair-word-direct-dual-entropy`: 2-channel-pair `u64` RLE directly from 16ch/4s layout.
- `group-word-direct-dual-entropy`: per-channel `u64` RLE directly from 16ch/4s layout.

It adds a host/firmware test path for hardware-generated input patterns and PC-side sigrok export. It does not change normal LA streaming, RLE policy, RAW pack kernels, BitScrambler code, or the existing LA frame protocol.

The waveform generator is currently HP-side hardware peripherals:

- PWM/divider clocks use the existing LEDC clock path on GPIO26..29.
- SPI source uses SPI3 hardware.
- UART-like source uses RMT loop transmit because UART1/2/0 are already reserved by target bridge/SWO/profile paths.

This is suitable for closed-loop functional validation, but it is not the final isolated benchmark source. Moving waveform generation to LP core remains the cleaner direction because it avoids consuming HP CPU/peripheral scheduling resources during full-chain LA benchmarks.

## Files Changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware Commands Added

CMSIS-DAP vendor commands were added for LA hardware pattern control:

- `HBPROBE_REQ_LA_HW_PATTERN_CONFIG`
- `HBPROBE_REQ_LA_HW_PATTERN_START`
- `HBPROBE_REQ_LA_HW_PATTERN_STOP`
- `HBPROBE_REQ_LA_HW_PATTERN_INFO`

The top-level TinyUSB vendor-control dispatcher in `main.c` now forwards these commands to the LA control handler.

## Hardware Pattern Pinout

Pattern outputs:

- GPIO26: SPI CS, UART TX, or PWM 20 MHz
- GPIO27: SPI SCK or PWM 10 MHz
- GPIO28: SPI MOSI or PWM 5 MHz
- GPIO29: low/static or PWM 2.5 MHz

Current test jumpers:

- GPIO26 -> LA0/GPIO39
- GPIO27 -> LA1/GPIO40
- GPIO28 -> LA2/GPIO41
- GPIO29 -> LA3/GPIO42

## Host Tool Additions

`hbprobe_bulk.py` now supports:

- `la-hw-pattern-start`
- `la-hw-pattern-stop`
- `la-hw-pattern-info`
- `la-raw-to-sr`

`la-capture-raw-buffer` can now optionally:

- read back a raw direct-PSRAM capture window,
- write raw bytes to `--output`,
- convert 16ch/4s BitScrambler raw data to a sigrok `.sr` file with 16 logic channels,
- invoke `sigrok-cli` protocol decoders.

`la-ep-in-bench --output` can write received LA bulk data to a file. With `--ep-count=2`, the file is USB completion order; it is not guaranteed waveform order until block sequence headers are added.

## Test Results

Build:

- Command: `source /Users/franklong/esp/esp-idf/export.sh >/dev/null && idf.py build`
- Result: pass

Python syntax:

- Command: `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`
- Result: pass

Whitespace:

- Command: `git diff --check`
- Result: pass

PWM hardware pattern:

- Command: `la-hw-pattern-start --hw-kind pwm --base-hz 20000000`
- Result: start/stop pass
- Output clocks: GPIO26 20 MHz, GPIO27 10 MHz, GPIO28 5 MHz, GPIO29 2.5 MHz

SPI closed-loop sigrok test:

- Pattern: SPI3, 1 MHz clock, repeated `0x3C, 0xA5`
- Capture: direct PSRAM raw-buffer, 10 MHz sample rate
- Readback: 65536 bytes
- sigrok export: pass
- sigrok SPI decode: pass, decoded `3C`/`A5` stream with expected partial frame artifacts at capture edges
- LA status: `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`, `edata_out_of_range=0`, `descriptor_wrap_count=0`
- Callback-window throughput: about 19.87 MB/s, matching 10 MHz x 16ch raw payload expectation

UART closed-loop sigrok test:

- Pattern: RMT UART-like 8N1 stream, 115200 baud
- Capture: direct PSRAM raw-buffer, 2 MHz sample rate
- Readback: 65536 bytes
- sigrok export: pass
- sigrok UART decode: pass, decoded repeated payload `55 00 FF A5 5A 33 CC 7E 81 18 42 24 66 99 0F F0`
- One final frame error occurred at the readback window edge, which is expected when the window ends inside a UART frame
- LA status: `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`, `edata_out_of_range=0`, `descriptor_wrap_count=0`
- Callback-window throughput: about 4.00 MB/s, matching 2 MHz x 16ch raw payload expectation

PSRAM ring to LA dual EP benchmark:

- Command: `la-ep-in-bench --source psram-ring --ep-count 2 --seconds 0.5 --buffer-bytes 4194304 --block-bytes 65536 --chunk-size 65536 --async-depth 4 --output /tmp/hbprobe_psram_2ep.bin`
- Result: pass
- Host window rate: about 40.63 MB/s
- Device completed rate: about 36.74 MB/s
- Endpoint completions: EP85=154, EP86=154
- Errors: `claim_fail=0`, `xfer_fail=0`, `stale=0`, `last_error=0`
- Cache sync: average 10 us, max 325 us
- Limitation: the output file is completion order across two endpoints; ordered waveform replay needs sequence metadata.

Normal 5 MHz streaming regression:

- First run had minor intermittent pressure: `rx_overflow=3`, `comp_overflow=1`, `usb_overflow=0`.
- After `la-reset`, retry passed cleanly:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=3`
  - `comp_ring_high_watermark=10`
  - `raw_direct_pack_avg/max=67/385 us`
  - PC throughput about 11.17 MB/s

PWM raw-pattern direct-PSRAM verification:

- Start/stop of the PWM source passed.
- The existing `la-raw-pattern-verify` path currently fails before receive setup with `setup_stage=3`, `setup_error=0x101` at `hbprobe_la_create_parlio()`, with a 4 MB direct-PSRAM payload and 1025 estimated descriptors.
- This is a direct-PSRAM setup issue, not a decoded waveform issue. SPI/UART closed-loop validation used the raw-buffer path successfully at lower direct-PSRAM setup load.

## Limitations

The current hardware pattern source is not LP core based. It may slightly perturb full-chain HP-side benchmark measurements, especially SPI because it uses a TX task to keep the SPI hardware fed. For functional validation this is acceptable; for final performance characterization, LP core or an external source is preferred.

The PSRAM -> 2x LA EP path tested here is still the existing benchmark source. It can move PSRAM-backed data over EP85/EP86 and write it on the PC, but it does not yet replay PRLE-compressed capture blocks with ordering metadata.

Two independent bulk IN endpoints need explicit per-block sequence numbers before the PC can reconstruct a single ordered waveform stream. Without this, completion-order files are valid throughput artifacts only.

## Next Work

1. Add ordered PRLE PSRAM replay over EP85/EP86 with a compact block header: stream id, sequence, payload length, format, and timestamp/sample base.
2. Move waveform generation to LP core or keep using an external generator for final performance measurements.
3. Extend the `.sr` writer to consume ordered PRLE/raw frames directly, not only direct raw-buffer readback.
4. Revisit the direct-PSRAM 4 MB setup failure seen by `la-raw-pattern-verify` after the current LA front-end work is stabilized.
