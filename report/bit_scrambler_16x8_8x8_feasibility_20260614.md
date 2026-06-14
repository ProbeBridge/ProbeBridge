# BitScrambler 16x8 / 8x8 Channel-Major Feasibility - 2026-06-14

## Scope

Question: can ESP32-P4 BitScrambler directly emit channel-major groups suitable for word-level RLE?

Targets:

- `16x8`: 16 channels x 8 samples = 16 output bytes, one byte per channel.
- `8x8`: 8 channels x 8 samples = 8 output bytes, one byte per channel.

This report only confirms feasibility. No firmware behavior was changed.

## BitScrambler Constraints Confirmed

From ESP-IDF BitScrambler documentation:

- Each instruction bundle executes in one BitScrambler cycle.
- Output register width is 32 bits.
- Source bits can reference only the current 64-bit input register as `0..63`.
- `write` can emit `0`, `8`, `16`, or `32` bits per bundle.
- `read` can consume `0`, `8`, `16`, or `32` bits per bundle.
- With `prefetch true`, startup preloads 64 bits into the input register.

Therefore a direct transform must fit the input bits needed for one output group inside the current 64-bit input window, unless the program can safely keep all earlier bits in scratch state. For this LA transpose, keeping 64 bits of first-half 16ch state while reading the next 64 bits is not practical with the available 32-bit previous-output register and two 16-bit counters, and source compatibility also prevents freely combining counter state with upper input-register bits.

## Current Production Configuration

Current `hbprobe_la.c` creates PARLIO RX with:

```c
.data_width = HBPROBE_LA_CHANNEL_COUNT, // 16
```

So the current production capture stream is 16-bit sample-major:

```text
sample0[15:0], sample1[15:0], ...
```

The existing `la_rx_chmajor_4s_16ch.bsasm` consumes:

```text
4 samples x 16 bits = 64 input bits
```

and emits:

```text
8 bytes:
  byte0 = ch0/ch1 4-sample nibbles
  ...
  byte7 = ch14/ch15 4-sample nibbles
```

This fits exactly in one 64-bit input window.

## 16x8 Feasibility

Direct `16x8` needs:

```text
8 samples x 16 bits = 128 input bits
```

but BitScrambler source inputs are only `0..63`.

A minimal assembler test that tries to reference input bit `64` fails:

```text
"set 4 64": 'Input 64 is not valid.
```

Conclusion:

- Direct `16x8` channel-major output from a 16-bit PARLIO stream is not feasible as a simple one-pass BitScrambler program.
- The current `16x4` layout is the largest direct 16ch transpose that naturally fits the 64-bit input window.
- A 16ch `8-sample/channel` format would need CPU post-processing, a multi-stage transform, a different hardware front end, or a non-channel-major intermediate format.

## 8x8 Feasibility

Direct `8x8` needs:

```text
8 samples x 8 bits = 64 input bits
```

This fits exactly in the BitScrambler input register if PARLIO RX is configured with `data_width=8`.

A temporary bsasm program was assembled successfully:

```text
Input:
  sample0[7:0] .. sample7[7:0]

Output:
  byte0 = ch0 samples0..7
  byte1 = ch1 samples0..7
  ...
  byte7 = ch7 samples0..7
```

Assembler result:

```text
Written 3 instructions and 0 32-bit words of LUT.
assembled_bytes 120
```

Conclusion:

- Direct `8x8` channel-major output is feasible.
- It requires a separate 8-channel PARLIO RX mode using `.data_width = 8` and mapping only the selected 8 LA GPIOs.
- If PARLIO remains at 16-bit width, 8 active channels still occupy 16-bit samples and `8 samples x 16 bits = 128 bits`, so direct `8x8` no longer fits.

## Practical Recommendation

Next implementation should be benchmark-only:

1. Add `la_rx_chmajor_8s_8ch.bsasm`.
2. Add a raw-memory/RLE benchmark mode that creates PARLIO RX with `data_width=8`.
3. Map LA channels 0..7 to GPIO39..46 initially.
4. Validate raw readback against a known pattern.
5. Add u8/u32/u64 word-level RLE over the resulting byte-aligned channel-major buffer.
6. Compare against current synthetic `8x8` benchmark and current hardware `16x4` path.

Do not change the default 16ch production path yet.

Expected benefit:

- 8ch input at 40 MHz becomes 40 MB/s instead of the current fixed 16ch 80 MB/s.
- Each channel has contiguous bytes, so RLE can scan words instead of extracting individual bits.
- This is the cleanest near-term way to test the channel-major word-RLE concept on real BitScrambler/PARLIO hardware.
