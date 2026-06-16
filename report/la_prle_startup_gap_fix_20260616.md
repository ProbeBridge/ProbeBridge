# PRLE Startup Gap Fix - 2026-06-16

## Scope

Fix the startup 44us blank windows seen in PRLE/direct-internal-pair 40MHz PWM
captures.

This task only changes the PRLE direct DMA benchmark/product path. Normal LA
streaming, RLE policy, USB descriptors, BitScrambler program, and host frame
format were not changed.

## Root Cause

The blank spans aligned with the direct DMA payload block cadence:

- direct block size: 32768 bytes
- 16ch raw rate: 2 bytes/sample
- samples per direct block: 16384 samples
- observed blank length: about 1760 samples = about 3520 raw bytes = 44us at 40MHz

PRLE frame dump before the fix showed zero runs encoded by firmware, not inserted
by SR/DSL conversion:

```text
frame 0: pair0 zero run 512 u64 words
frame 1: pair0 zero run 55 u64 words at word 0
frame 2: pair0 zero run 55 u64 words at word 55
frame 3: pair0 zero run 55 u64 words at word 110
frame 4: pair0 zero run 55 u64 words at word 165
frame 5: pair0 zero run 55 u64 words at word 220
frame 6: pair0 zero run 40 u64 words at word 275
```

That pattern is consistent with encoding the first direct DMA circular payload
cycle before all block contents are valid from the application's point of view.

## Fix

Changed:

```text
code/hbprobe/main/hbprobe_la.c
```

The direct-internal-pair path now discards the first full direct DMA payload ring
before queuing blocks for PRLE encoding:

```text
direct_warmup_bytes = direct_payload_bytes
first encoded block threshold = direct_warmup_bytes + direct_block_bytes
stop threshold = target_bytes + direct_warmup_bytes
```

With the current payload:

```text
direct_payload_bytes = 196608
direct_block_bytes   = 32768
direct_block_count   = 6
```

At 40MHz x 16ch this costs about 2.46ms of startup warmup, but keeps the encoded
target length unchanged.

## Build And Flash

Build:

```text
source /Users/franklong/esp/esp-idf/export.sh >/dev/null
idf.py -C code/hbprobe build
```

Result: PASS.

Flash:

```text
idf.py -C code/hbprobe -p /dev/cu.usbmodem11301 flash
```

Result: PASS.

## Test

Waveform setup:

- GPIO26 -> GPIO39 -> D0: 20MHz PWM
- GPIO27 -> GPIO40 -> D1: 10MHz PWM
- GPIO28 -> GPIO41 -> D2: 5MHz PWM
- GPIO29 -> GPIO42 -> D3: 2.5MHz PWM
- GPIO30..34 and GPIO36..38 held low during the test to avoid floating-channel
  RLE rejection.

Capture command:

```text
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --target-bytes 4194304 \
  --psram-buffer-bytes 2097152 \
  --payload-bytes 196608 \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-drain-seconds 0.5 \
  --timeout-ms 10000 \
  --stream-timeout-ms 100 \
  --prle-output /tmp/hbprobe_prle_40m_pwm_gapfix_blocks.bin \
  --sr-output /tmp/hbprobe_prle_40m_pwm_gapfix.sr \
  --quiet
```

Archived outputs:

```text
capture/la_prle_gapfix_20260616/hbprobe_prle_40m_pwm_gapfix.sr
capture/la_prle_gapfix_20260616/hbprobe_prle_40m_pwm_gapfix.dsl
```

## Result

Before fix, D0..D3 blank spans in the startup region:

| Start sample | End sample | Duration |
| ---: | ---: | ---: |
| 16380 | 18144 | 44.1us |
| 34528 | 36288 | 44.0us |
| 52672 | 54432 | 44.0us |
| 70816 | 72576 | 44.0us |
| 88960 | 90720 | 44.0us |

After fix:

```text
blank_spans >= 100 samples in first 300000 samples: 0
```

PRLE status after fix:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
direct_completed_blocks=128
direct_encoded_blocks=128
raw_bytes_encoded=4194304
bytes_observed=4394937
```

The `bytes_observed - raw_bytes_encoded` delta is expected because the first
196608-byte payload ring is treated as warmup and not encoded.

## Remaining Notes

- This fixes startup stale/gap artifacts for direct-internal-pair PRLE capture.
- It does not yet validate every protocol waveform for sample-continuity.
- The no-gap/counter task should use a counter pattern next, because square-wave
  half-period stats can still show large values at final capture tail or source
  phase boundaries even when no startup blank span exists.
