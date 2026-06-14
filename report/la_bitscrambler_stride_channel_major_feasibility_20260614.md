# 16ch PARLIO Raw Buffer To BitScrambler Channel-Major Feasibility

Date: 2026-06-14

## Question

Can we capture 16-channel PARLIO RX raw sample-major data into internal RAM, then feed every other byte to BitScrambler so the output becomes true channel-major?

Short answer: not with the current public BitScrambler loopback API and not as a practical realtime path. It is only feasible if the lower and upper 8-bit lanes are first made contiguous, or if we add a custom strided GDMA descriptor feeder. The strided descriptor approach is useful for a small diagnostic, but not a 40MHz x16ch production path.

## Current BitScrambler Limit

The current 16ch BitScrambler program transforms one 64-bit window:

- input: 4 samples x 16 bits
- output: 8 bytes
- each output byte contains two channels, four samples per channel as two nibbles

This is `la_rx_chmajor_4s_16ch.bsasm`.

The existing 8ch program can output true channel-major bytes:

- input: 8 samples x 8 bits
- output: 8 bytes
- each output byte is one channel, 8 samples

This is `la_rx_chmajor_8s_8ch.bsasm`.

The reason 8ch works and 16ch does not is the BitScrambler input mapping window. The assembler accepts input bits from the current 64-bit input region (`0..63`) plus auxiliary/counter/LUT sources. A true `16ch x 8 samples` transform needs 128 input bits to produce 16 output bytes where each channel byte combines samples 0..7.

Therefore a single linear 16-bit sample stream cannot be transformed directly into `16 bytes = 16 channels x 8 samples` channel-major output by one simple BitScrambler program.

## Proposed Stride Idea

Raw 16-bit PARLIO samples in memory look like:

```text
lo0 hi0 lo1 hi1 lo2 hi2 ...
```

If hardware could feed only `lo0 lo1 lo2 ...` to the 8ch BitScrambler program, it would produce channel-major bytes for channels 0..7. A second pass over `hi0 hi1 hi2 ...` would produce channels 8..15.

That would make the BitScrambler output channel-major, but it requires a byte-stride input source.

## Driver/API Reality

The ESP-IDF BitScrambler loopback driver supports memory-to-BitScrambler-to-memory using GDMA, but `bitscrambler_loopback_run()` mounts one contiguous input buffer and one contiguous output buffer:

- one `gdma_buffer_mount_config_t` for `buffer_in`
- one `gdma_buffer_mount_config_t` for `buffer_out`
- no stride parameter
- no scatter list exposed by the public API

Relevant local source:

- `/Users/franklong/esp/esp-idf/components/esp_driver_bitscrambler/src/bitscrambler_loopback.c`
- `bitscrambler_loopback_run()`

So the exact "take every other byte" path is not available through the public loopback API.

## Could We Force It With GDMA Descriptors?

Theoretically yes for a small diagnostic:

- Build a custom GDMA TX link list where each descriptor points at one low byte or a short low-byte run.
- Feed that descriptor chain into BitScrambler loopback.
- Repeat for high bytes.

But as a production path this is not practical:

- 40MHz x16ch raw input is 80MB/s.
- Each 8-bit lane is 40MB/s.
- A one-byte stride descriptor chain would require extremely high descriptor cadence.
- Even grouping is hard because the source layout alternates every byte.
- Descriptor setup and link memory would dominate and defeat the purpose.

If we first compact low/high bytes in CPU, the BitScrambler can process them, but the CPU compaction is the same class of bottleneck as the current channel-major conversion.

## Test Decision

I did not implement the exact runtime test because the requested path is not supported by the current driver and a custom one-byte-stride GDMA feeder would only prove a diagnostic corner, not product feasibility.

A useful follow-up test would be:

1. Add a benchmark-only custom BitScrambler loopback feeder using private GDMA APIs.
2. Limit it to a tiny block, for example 256 or 1024 samples.
3. Verify low-byte lane through `la_rx_chmajor_8s_8ch.bsasm`.
4. Verify high-byte lane the same way.
5. Record descriptor count and setup time.

Expected result: functional for small blocks, not viable for 40MHz continuous or bounded high-speed capture.

## Product Implication

For 16ch 40MHz realtime compression, the better directions are:

1. Change the frontend layout so BitScrambler receives an 8-bit lane stream directly.
2. Use two 8-bit capture passes only if the hardware can provide low/high byte lanes separately.
3. Add FPGA/front-end assist to emit channel-major or 8-bit lane-major data.
4. Investigate whether a more complex BitScrambler program can use counters/last-output registers to stage part of the transform, but the current 64-bit input window makes a clean 16ch/8sample transpose unlikely.

Bottom line: direct word RLE is fast enough if data is already channel-major. The unresolved problem remains forming channel-major data cheaply for 16ch.

