# LA BitScrambler 16x8 State Capacity Review - 2026-06-17

## Scope

Question: can ESP32-P4 BitScrambler directly transform a 16-bit PARLIO
sample-major stream into:

```text
16 bytes per group
1 byte per channel
8 samples per byte
```

This report revisits the earlier feasibility notes with the ESP32-P4 TRM and
the ESP-IDF assembler/driver source. No firmware behavior was changed.

## Evidence Checked

- ESP32-P4 TRM, Chapter 59 BitScrambler:
  - Section 59.2 lists processing up to 32 bits per DMA clock period.
  - Section 59.2 lists input registers able to read 0, 8, 16, or 32 bits per
    clock cycle.
  - Section 59.2 lists output registers able to write 0, 8, 16, or 32 bits per
    clock cycle.
  - Section 59.2 lists 8 x 257-bit instruction memory.
  - Section 59.3.1 describes a 64-bit input register fed by the DMA stream.
  - Section 59.3.1 describes a 32-bit output register.
  - Section 59.3.1 describes previous-output, counters, LUT output, and
    comparator sources.
  - Section 59.4.1 defines CTL_READ_IN and CTL_WR_OUT as 0/8/16/32 bit fields.
- ESP-IDF documentation:
  - `/Users/franklong/esp/esp-idf/docs/en/api-reference/peripherals/bitscrambler.rst`
  - It matches the TRM summary: one 64-bit input register, one 32-bit output
    register, 0/8/16/32-bit read/write, and 8 instructions.
- ESP-IDF assembler:
  - `/Users/franklong/esp/esp-idf/tools/bsasm.py`
  - It accepts source input bits only in the current `0..63` input region plus
    auxiliary/counter/LUT/previous-output sources.
  - It rejects `read`/`write` sizes other than 0, 8, 16, and 32.

## Existing Working Layouts

Current 16-channel production BitScrambler program:

```text
input:  4 samples x 16 channels = 64 bits
output: 8 bytes
        byte0 = ch0/ch1 samples0..3
        ...
        byte7 = ch14/ch15 samples0..3
```

This is `code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm`.

Existing 8-channel program:

```text
input:  8 samples x 8 channels = 64 bits
output: 8 bytes
        byte0 = ch0 samples0..7
        ...
        byte7 = ch7 samples0..7
```

This is `code/hbprobe/main/la_rx_chmajor_8s_8ch.bsasm`.

The 8-channel case fits because `8ch * 8 samples = 64 bits`.

## Why 16x8 Is Different

The desired 16-channel byte-major group needs:

```text
16 channels x 8 samples = 128 source bits
```

At the point where samples 4..7 are in the current 64-bit input register, the
program must still retain samples 0..3 for all 16 channels:

```text
16 channels x 4 earlier samples = 64 bits of older state
```

The only writable state that can survive across the reads is:

```text
previous-output register: 32 bits
counter A + counter B:   32 bits
total:                   64 bits
```

So the state is exactly full before any output byte is emitted.

## Output Destroys The Needed State

To emit final channel-major bytes, the program must write to the output FIFO.
After a write, the previous-output register becomes the value sent to the
output register in that cycle. That consumes the previous-output register as
scratch state.

If the first channel byte is written with `write 8`:

- The final byte contains only 4 bits from the old half for that consumed
  channel.
- The remaining 15 channels still need:

```text
15 channels x 4 earlier sample bits = 60 bits
```

- Available storage after the write is at most:

```text
counters:             32 bits
preserved output bits: 24 bits
total:                56 bits
```

This is already short by 4 bits.

The same deficit appears for larger writes:

| First write | Channels emitted | Earlier-state bits still needed | Max remaining scratch bits |
|---|---:|---:|---:|
| `write 8` | 1 | 60 | 56 |
| `write 16` | 2 | 56 | 48 |
| `write 32` | 4 | 48 | 32 |

The final bytes themselves cannot carry arbitrary scratch bits for channels
that have not been emitted yet, because those bits are visible output and are
fixed by the required channel-major format.

This makes a one-pass final `16ch x 8sample` channel-major stream impractical
with the documented BitScrambler state model, even after considering the
previous-output register and both counters.

## Source Compatibility Also Hurts

TRM Section 59.3.1 notes source restrictions. In particular, a given
instruction cannot freely source both the high 32 bits of the input FIFO and
the counter registers. A 16x8 output byte needs:

- earlier 4 sample bits from saved state
- sample4/sample5 bits from the low half of the current input register
- sample6/sample7 bits from the high half of the current input register

So even if state capacity were enough, emitting bytes that combine counter
state with upper input-register bits would require extra staging cycles. Those
extra cycles further increase state pressure and instruction pressure.

## Conclusion

The earlier "64-bit input window" explanation was incomplete. The stronger
conclusion is:

```text
Direct final 16ch x 8sample channel-major output is not a viable one-pass
BitScrambler transform on ESP32-P4.
```

It is not merely an immature IDF demo limitation. It follows from the TRM
datapath:

- 64-bit input register
- 32-bit previous-output register
- two 16-bit counters
- 32-bit maximum write per cycle
- previous-output state overwritten by final writes
- only eight instructions
- source compatibility restrictions

## Product Decision

Do not spend more product-path time trying to force 16ch true channel-major
output from BitScrambler alone.

Keep the current product compression path:

```text
PARLIO 16-bit sample-major
-> BitScrambler 16ch/4sample, 2-channel-pair group layout
-> 2ch-pair u64 entropy/RLE/RAW mix
-> PSRAM block writer
```

This matches the current best benchmark path:

- `2ch-pair u64` RLE avoids materializing true channel-major data.
- It keeps the RLE unit as adjacent `u64` comparisons.
- It sacrifices strict per-channel independence, but this is the current price
  for 40MHz x 16ch headroom.

## Next Work

To get PRLE mix to 16ch 40MHz with useful margin, the next engineering work
should target the product path, not true channel-major formation:

1. Keep `direct-internal-pair` as the product codec.
2. Implement the PRLE2 frame/block writer so mixed RAW/RLE pair payloads do not
   require expensive compact/staging passes.
3. Keep PSRAM writer, cache sync, and USB submission asynchronous.
4. Use high-entropy pair RAW fallback only inside bounded PSRAM capture, and
   stop/report overflow when the post-compression rate exceeds downstream
   readout bandwidth.
5. Re-profile 40MHz product workloads against the 409us/32KB block interval,
   targeting less than 300us average encode+enqueue time.
