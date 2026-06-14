# LA 40MHz raw pattern readback

Date: 2026-06-14

Base commit: `dff8e33 la: route rx clock to io26`

## Goal

- Move PARLIO RX sample clock output from IO26 to IO23.
- Use 40MHz PARLIO RX clock for raw-buffer capture.
- Generate test square waves:
  - IO26: 20MHz
  - IO27: 10MHz
  - IO28: 5MHz
  - IO29: 2.5MHz
- User wiring target:
  - IO26 -> IO39 / LA0
  - IO27 -> IO40 / LA1
  - IO28 -> IO41 / LA2
  - IO29 -> IO42 / LA3
- Let PC read raw capture buffer and validate the sampled pattern.

## Files Changed

- `code/hbprobe/main/CMakeLists.txt`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware Changes

PARLIO RX clock:

- `HBPROBE_LA_RX_CLK_OUT_GPIO` changed from `GPIO_NUM_26` to `GPIO_NUM_23`.
- Existing forced GPIO matrix output path is retained:
  - route `PARLIO_RX_CLK_PAD_OUT_IDX`
  - force `GPIO.func_out_sel_cfg[gpio].oen_sel = 1`
  - enable GPIO output

High-speed pattern clocks:

- Added LEDC dependency.
- Added vendor commands:
  - `HBPROBE_REQ_LA_PATTERN_CLOCK_START = 0x4B`
  - `HBPROBE_REQ_LA_PATTERN_CLOCK_STOP = 0x4C`
  - `HBPROBE_REQ_LA_RAW_MEM_READ = 0x4D`
- LEDC uses four timers and four channels, 1-bit duty, PLL_F80M source.
- Output map:
  - `GPIO26 = 20MHz`
  - `GPIO27 = 10MHz`
  - `GPIO28 = 5MHz`
  - `GPIO29 = 2.5MHz`

Raw buffer readback:

- Raw-memory benchmark buffers are now retained after stop so the PC can read them.
- Buffers are released when starting normal LA capture or starting a non-raw benchmark.
- `HBPROBE_REQ_LA_RAW_MEM_READ` reads retained raw buffer through an internal 1024-byte control-transfer bounce buffer.
- This avoids passing PSRAM directly to TinyUSB EP0.

## Host Tool Changes

New commands:

```bash
hbprobe_bulk.py la-pattern-clock-start --base-hz 20000000
hbprobe_bulk.py la-pattern-clock-stop
hbprobe_bulk.py la-raw-pattern-verify --sample-rate 40000000 \
  --buffer-bytes 4194304 --target-bytes 524288 \
  --read-bytes 65536 --rx-bytes 32768 --seconds 2
```

`la-raw-pattern-verify` flow:

1. Start IO26..29 LEDC pattern clocks.
2. Start direct PSRAM raw-memory capture at 40MHz.
3. Auto-stop at target bytes.
4. Read back retained raw BitScrambler buffer.
5. Decode 4-sample group-major raw format.
6. Validate LA0..LA3 against expected square-wave half-periods:
   - LA0: 1 sample
   - LA1: 2 samples
   - LA2: 4 samples
   - LA3: 8 samples

## Build and Flash

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: PASS
- `idf.py build`: PASS
- `idf.py -p /dev/cu.usbmodem11101 flash`: PASS

## Test Results

Pattern clock command:

- `la-pattern-clock-start`: PASS
- `la-pattern-clock-stop`: PASS

40MHz raw readback smoke:

- Mode: `direct-psram-dma`
- Sample rate: `40MHz`
- Buffer: `4MB`
- Target: `512KB`
- Readback: `64KB`
- `rx_overflow=0`
- `edata_out_of_range_count=0`
- `raw_mem_descriptor_wrap_count=0`
- `raw_mem_bytes_observed=528313`
- `raw_read_bytes=65536`

Pattern validation result before confirmed jumper wiring:

- FAIL, with about 25% error on LA0..LA3.
- BitScrambler raw format and host decoder were cross-checked against `la_rx_chmajor_4s_16ch.bsasm` and the production raw packer.
- This failure is treated as expected until IO26..29 are physically wired to IO39..42 and the waveform is confirmed.

40MHz RX clock count-only check:

- Command: `la-rx-start --sample-rate 40000000`
- `sample_rate_hz=40000000`
- `rx_overflow=0`
- final `partial_bytes_per_sec` about `78.9MB/s`
- RX clock output is now on IO23.

Normal LA streaming regression:

- Command: `la-capture --sample-rate 5000000 --seconds 0.3 --quiet`
- First short run had intermittent `rx_overflow=5`.
- Second run was clean:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - PC observed throughput about `11.17MB/s`

## Current Commands for Wiring Test

After wiring IO26..29 to IO39..42:

```bash
hbprobe_bulk.py la-raw-pattern-verify --sample-rate 40000000 \
  --buffer-bytes 4194304 --target-bytes 524288 \
  --read-bytes 65536 --rx-bytes 32768 \
  --seconds 2 --timeout-ms 15000 --max-error-pct 5
```

To observe RX clock only:

```bash
hbprobe_bulk.py la-rx-start --sample-rate 40000000 --quiet
```

Probe IO23, then stop:

```bash
hbprobe_bulk.py la-stop
```

## Notes

- IO26 is no longer RX clock. It is now the 20MHz pattern output.
- IO23 is the PARLIO RX sample clock output.
- The 20MHz input is exactly Nyquist for 40MHz sampling, so LA0 is phase-sensitive. If LA1..LA3 validate but LA0 is marginal, that is expected and should be treated separately from raw-buffer correctness.
