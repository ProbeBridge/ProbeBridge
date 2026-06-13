# LA BitScrambler Debug Capture

Date: 2026-06-13

## Goal

Add a direct validation path for the ESP32-P4 PARLIO RX hardware BitScrambler reorder. The debug path captures the BitScrambler DMA output before RLE compression, reads it back to the PC, and decodes it with an independent Python implementation of the expected 4-sample channel-block-major layout.

## Firmware Changes

Added LA vendor requests:

```text
0x34 HBPROBE_REQ_LA_DEBUG_CAPTURE_START
0x35 HBPROBE_REQ_LA_DEBUG_CAPTURE_CLEAR
0x36 HBPROBE_REQ_LA_DEBUG_CAPTURE_INFO
0x37 HBPROBE_REQ_LA_DEBUG_CAPTURE_READ
```

Added `hbprobe_la_debug_capture_info_t`:

```c
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t state;
    uint32_t sample_rate_hz;
    uint32_t requested_len;
    uint32_t captured_len;
    uint32_t captured;
    uint32_t overflow;
    uint32_t last_error;
} hbprobe_la_debug_capture_info_t;
```

The one-shot capture path:

```text
LA_DEBUG_CAPTURE_START
  -> stop/clear any previous debug capture
  -> allocate PARLIO/debug buffers
  -> create PARLIO RX
  -> attach/start RX BitScrambler
  -> arm one PARLIO receive
  -> PARLIO partial RX callback copies BitScrambler DMA output into fixed RAM buffer
  -> captured flag is set
  -> PC reads the fixed buffer with offset + length control reads
```

This path does not enqueue raw data into the normal RLE pipeline and does not use the LA compressed USB IN endpoint.

## PC Tool Changes

Added `hbprobe_bulk.py la-debug-reorder`.

Example:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py \
  la-debug-reorder \
  --sample-rate-hz 1000000 \
  --raw-output /tmp/hbprobe_la_bs.raw \
  --decoded-output /tmp/hbprobe_la_samples.csv \
  --preview-samples 32
```

Optional compare patterns:

```text
static-low
static-high
counter16
alternating-aaaa-5555
walking-channel
```

Example with compare:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py \
  la-debug-reorder \
  --sample-rate-hz 1000000 \
  --expected-pattern walking-channel
```

The compare is only meaningful when the LA input pins are driven by a matching external pattern source.

## Decode Rule

The PC decoder reverses the implemented hardware output layout:

```text
byte0: ch0 sample0..3 in bits0..3, ch1 sample0..3 in bits4..7
byte1: ch2 sample0..3 in bits0..3, ch3 sample0..3 in bits4..7
...
byte7: ch14 sample0..3 in bits0..3, ch15 sample0..3 in bits4..7
```

For every 8-byte group:

```text
decoded_sample[group * 4 + phase].bit[channel]
    = raw[group * 8 + channel / 2].bit[((channel & 1) * 4) + phase]
```

This independent decoder is the reference used to inspect or compare the hardware BitScrambler output.

## Validation Run

Commands run:

```bash
code/hbprobe/.venv/bin/python -m py_compile code/hbprobe/tools/hbprobe_bulk.py
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py --help
source /Users/franklong/esp/esp-idf/export.sh >/dev/null 2>&1 && idf.py build
```

Results:

- Python syntax check passed.
- CLI help shows `la-debug-reorder` and its arguments.
- `idf.py build` passed.
- Firmware image generated: `code/hbprobe/build/hbprobe.bin`.
- App size: `0xb6e10` bytes, smallest app partition `0x100000`, free `0x491f0` bytes.

## Hardware Validation Status

No jumper or DSLogic wiring is required for this code-preparation task.

The next hardware validation step needs a controlled source for the 16 LA input pins. With only one ESP32-P4 board available, the practical first test should be a reduced-channel loopback/pattern test or an external pattern source. When that step starts, provide an explicit wiring table before asking for jumper or DSLogic connections.

Recommended staged tests:

1. Low-rate static or simple toggling pattern to confirm capture can complete and be read back.
2. Walking-channel pattern to confirm channel ordering.
3. Alternating `0xAAAA/0x5555` to confirm adjacent bit ordering.
4. Counter or pseudo-random pattern to stress byte/group ordering.
5. Repeat at 10 MHz after mapping is confirmed at low rate.

