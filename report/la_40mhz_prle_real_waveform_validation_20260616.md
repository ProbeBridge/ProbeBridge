# 40MHz PRLE Real Waveform Validation - 2026-06-16

## Scope

Item 3: validate 40MHz real waveform capture through:

```text
PARLIO RX -> BitScrambler -> internal DMA buffer -> pair-u64 PRLE -> PSRAM fixed blocks -> LA EP IN -> host PRLE decode -> sigrok .sr
```

Base commit:

- `66b5189 la: decode streamed prle blocks on host`

No code was changed for this item. This is a validation report only.

## Test Setup

Current jumper assumption:

- GPIO26 -> LA0/GPIO39
- GPIO27 -> LA1/GPIO40
- GPIO28 -> LA2/GPIO41
- GPIO29 -> LA3/GPIO42

Common PRLE capture command shape:

```text
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --target-bytes 8388608 \
  --psram-buffer-bytes 2097152 \
  --payload-bytes 196608 \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-drain-seconds 1.0 \
  --timeout-ms 10000 \
  --stream-timeout-ms 100 \
  --prle-output <out.bin> \
  --sr-output <out.sr> \
  --quiet
```

The 8 MiB raw target corresponds to `4194304` 16-channel samples at 40MHz.

## Result Summary

| Test | Result | Key Evidence |
| --- | --- | --- |
| 40MHz PWM PRLE capture | Partial | PRLE/USB/decode path passed, but D1/D2/D3 waveform validation showed long gaps |
| 40MHz SPI PRLE capture, 5MHz SCK | Failed | `encode_overflow=256`, no PRLE frames written |
| 40MHz SPI PRLE capture, 1MHz SCK | Failed | `encode_overflow=256`, no PRLE frames written |
| 40MHz UART PRLE capture, 115200 baud | Passed | no overflows, 3 streamed blocks, sigrok UART decoder emitted bytes |
| Normal 5MHz LA streaming regression | Retry pass | first run `comp_overflow=5`; `la-reset` retry passed cleanly |

## 40MHz PWM Test

Started waveform source:

```text
la-hw-pattern-start --hw-kind pwm --base-hz 20000000
```

Expected outputs:

- D0/GPIO26: 20MHz
- D1/GPIO27: 10MHz
- D2/GPIO28: 5MHz
- D3/GPIO29: 2.5MHz

Capture result:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
direct_completed_blocks=256
direct_encoded_blocks=256
frame_count=256
psram_block_finalized_count=1
usb_stream_submit/complete=1/1
usb_stream_claim/xfer/stale=0/0/0
host blocks=1
sequence_errors=0
sorted_sequence_errors=0
decoded frames=256
decoded samples=4194304
```

Sigrok check:

```text
sigrok-cli -i /tmp/hbprobe_prle_40m_pwm.sr --show
Samplerate: 40000000
Channels: 16
Logic unitsize: 2
Logic sample count: 4194304
```

Frequency check from decoded `.sr`:

```text
D0: measured 20.000MHz, error 0.0000%
D1: measured 6.137MHz, error 38.6301%, max half interval 1760 samples
D2: measured 0.815MHz, error 83.7022%, max half interval 90727 samples
D3: measured 0.407MHz, error 83.7086%, max half interval 90731 samples
```

Decoded sample preview showed a correct 4-bit pattern at the beginning:

```text
6 1 0 3 2 5 4 f e 9 8 b a d c 7 ...
```

Later samples showed only lower bits toggling:

```text
2 3 3 1 1 0 0 0 0 1 1 3 3 2 ...
```

Cross-check with the existing raw-buffer pattern verifier also failed at high-rate PWM:

```text
GPIO26->LA0 20MHz: measured 5.703MHz, error 71.484%
GPIO27->LA1 10MHz: measured 2.852MHz, error 71.483%
GPIO28->LA2  5MHz: measured 5.026MHz, error 0.521%
GPIO29->LA3 2.5MHz: measured 2.503MHz, error 0.132%
```

Interpretation: the PRLE transport/decode path is not the only suspect. The high-frequency GPIO26/GPIO27 PWM pattern source and/or phase/aliasing of the local loopback needs separate validation with DSLogic before using it as a pass/fail criterion.

## 40MHz SPI Tests

Started waveform sources:

```text
la-hw-pattern-start --hw-kind spi --spi-clock-hz 5000000
la-hw-pattern-start --hw-kind spi --spi-clock-hz 1000000
```

Both 5MHz and 1MHz SCK failed in the same way:

```text
raw_overflow=0
encode_overflow=256
psram_overflow=0
direct_completed_blocks=256
direct_encoded_blocks=256
frame_count=0
psram_block_finalized_count=0
usb_stream_submit/complete=0/0
host blocks=0
```

The front-end still observed the expected 40MHz x 16ch byte rate:

```text
bytes_observed=8392633
observed_rate ~= 75-76 MB/s over start/stop window
```

Interpretation: this is not a USB or PARLIO front-end failure. The current production PRLE benchmark path only emits `pair-u64 RLE` frames and rejects a pair when compressed data is not smaller than the pair raw payload. SPI combines CS/SCK/MOSI in the first pairs and is too high entropy for this pair-only RLE format. The product path needs mixed raw/RLE frames or per-pair raw fallback before SPI can be expected to pass.

## 40MHz UART Test

Started waveform source:

```text
la-hw-pattern-start --hw-kind uart --uart-baud 115200
```

Capture result:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
direct_completed_blocks=256
direct_encoded_blocks=256
raw_queue_high_watermark=4/6
frame_count=256
min/avg/max_frame_bytes=556/670/826
compression_ratio_x1000=48878
psram_block_finalized_count=3
usb_stream_submit/complete=3/3
usb_stream_claim/xfer/stale=0/0/0
host blocks=3
payload_bytes=171623
sequence_errors=0
sorted_sequence_errors=0
duplicates=0
decoded frames=256
decoded samples=4194304
```

Sigrok check:

```text
sigrok-cli -i /tmp/hbprobe_prle_40m_uart.sr --show
Samplerate: 40000000
Channels: 16
Logic unitsize: 2
Logic sample count: 4194304
```

Sigrok UART decoder command:

```text
sigrok-cli -i /tmp/hbprobe_prle_40m_uart.sr -P uart:rx=D0:baudrate=115200
```

Decoder emitted UART bytes including:

```text
FF A5 5A 33
```

There were a few frame errors near the decoded window boundaries; this is expected when a capture window starts or stops inside a UART frame.

## Normal 5MHz Streaming Regression

First run:

```text
rx_overflow=0
comp_overflow=5
usb_overflow=0
raw_ring_high_watermark=6
comp_ring_high_watermark=32
```

After `la-reset`, retry passed:

```text
rx_overflow=0
comp_overflow=0
usb_overflow=0
raw_ring_high_watermark=3
comp_ring_high_watermark=5
raw_direct_pack_avg/max=67/656 us
PC throughput ~= 11.17 MB/s
```

This confirms the known intermittent 5MHz normal streaming queue pressure still exists, but it did not persist after reset.

## Conclusion

The host PRLE receive/decode path is usable:

- PRLE blocks can be streamed over LA EP IN.
- Blocks can be sorted by sequence.
- Pair-u64 RLE can be decoded to sigrok `unitsize=2`.
- `sigrok-cli` can read the generated `.sr`.
- A real UART waveform captured at 40MHz can be decoded by sigrok.

The item is not fully complete for product validation:

- SPI at 1MHz and 5MHz fails because current PRLE production path has no mixed raw fallback.
- PWM high-frequency validation is not reliable enough yet; GPIO26/GPIO27 high-rate pattern output or loopback needs DSLogic confirmation.
- Normal 5MHz streaming still has intermittent comp queue pressure on first run.

## Blocking Recommendation

Stop before item 4 and confirm next direction.

Recommended next implementation before more protocol validation:

1. Add mixed raw/RLE frame support to the PRLE PSRAM block format.
2. Allow pair-u64 RLE for compressible pairs and raw pair payload for high-entropy pairs.
3. Extend host decoder to handle mixed raw/RLE pair records.
4. Re-run 40MHz SPI 1MHz/5MHz validation.

This is the most direct fix for the observed SPI `encode_overflow=256` failure.
