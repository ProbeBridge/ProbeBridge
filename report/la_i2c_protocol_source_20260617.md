# LA I2C Protocol Source - 2026-06-17

Base commit: `506fe00 tools: report counter channel edge stats`

## Scope

This patch moves I2C protocol batch coverage from `pending-source` to an initial runnable source.

Changed files:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/la_protocol_batch_test.py`

No normal LA streaming, PRLE encoder, USB aggregation, BitScrambler program, RLE/RAW policy, or host LA frame protocol was changed.

## Implementation

Added hardware pattern kind:

- `i2c`
- firmware enum value: `6`
- source pins:
  - GPIO26 = SCL
  - GPIO27 = SDA
  - GPIO28/GPIO29 = low
- expected loopback:
  - GPIO26 -> GPIO39 / LA0 / D0
  - GPIO27 -> GPIO40 / LA1 / D1

Host command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind i2c \
  --i2c-clock-hz 100000
```

The firmware source is intentionally narrow: it bitbangs repeated I2C write transactions at the requested clock, clamped to 500 kHz. It is a test waveform source, not a product I2C engine and not a benchmark-quality low-interference waveform generator.

## Build And Flash

Build command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: pass.

Flash command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: pass. The workflow used USB Serial/JTAG and returned the board to the app automatically.

## I2C Test

Command:

```bash
python3 skill/la_protocol_batch_test.py \
  --output-dir capture/la_protocol_batch_20260617_i2c \
  --protocol i2c \
  --dsview \
  --target-bytes 262144 \
  --psram-buffer-bytes 1048576 \
  --stream-drain-seconds 0.3 \
  --timeout-ms 10000 \
  --stream-timeout-ms 100 \
  --sample-rate-hz 40000000 \
  --i2c-clock-hz 100000
```

Artifacts:

- `capture/la_protocol_batch_20260617_i2c/i2c.sr`
- `capture/la_protocol_batch_20260617_i2c/i2c.dsl`
- `capture/la_protocol_batch_20260617_i2c/i2c.prle.bin`
- `capture/la_protocol_batch_20260617_i2c/i2c.sigrok.txt`
- `capture/la_protocol_batch_20260617_i2c/manifest.json`

Batch result:

- start: pass
- PRLE capture: pass
- stop: pass
- sigrok decode: pass
- DSView conversion: pass
- manifest `ok=true`

PRLE capture status:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `late_callback_count=0`
- `direct_edata_out_of_range_count=0`
- `usb_stream_claim_fail_count=0`
- `usb_stream_xfer_fail_count=0`

Sigrok decoded I2C events, including address/write/data/ACK/STOP records.

## Limitation

The current I2C source is CPU bitbang. During simultaneous PRLE capture/encode it can show boundary artifacts in decoded bytes. This is acceptable for moving I2C from "no test source" to "runnable protocol smoke test", but it is not the final waveform source for clean protocol conformance testing.

Recommended later improvement:

- Replace the bitbang source with RMT or another peripheral-timed source if I2C waveform quality becomes a gate.
- Keep this source as a low-cost smoke test path.

## Normal Streaming Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 5000000 \
  --seconds 1 \
  --timeout-ms 10000 \
  --quiet
```

Result:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=32/32`

The 5 MHz normal streaming path did not regress, though the comp ring still reached full high-watermark without overflowing.

## Conclusion

I2C is now included in the runnable protocol batch path with `.sr`, `.dsl`, and sigrok decode output. The remaining Task4 pending cases are USB PD CC, DP AUX, and MIPI LP, which still need waveform sources and/or decoder strategy.

