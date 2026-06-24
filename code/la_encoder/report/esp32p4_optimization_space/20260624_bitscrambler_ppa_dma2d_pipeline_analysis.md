# Bitscrambler/PPA/DMA2D reorder pipeline analysis

Date: 2026-06-24

## Problem

The previous optimization candidates share a common issue: they split a time-contiguous pair stream. That either forces CPU reconstruction before encoding, or lowers compression ratio by encoding many short row/lane streams.

Desired encoder input for each pair is still:

```text
pairN: group0, group1, group2, ...
```

Current 16ch/4-sample Bitscrambler output is:

```text
group0: pair0, pair1, ..., pair7
group1: pair0, pair1, ..., pair7
...
```

So the remaining problem is an 8-column byte transpose over the DMA block.

## Multiple Bitscrambler calls

For live capture, this is not a good path.

- `hbprobe_la_start_bitscrambler()` creates one RX Bitscrambler attached to `SOC_BITSCRAMBLER_ATTACH_PARL_IO`.
- ESP-IDF's Bitscrambler driver uses a single hardware object (`BITSCRAMBLER_LL_GET_HW(0)`), with one RX channel claim.
- Reprogramming or rerunning different RX programs during a live capture would require reset/reload/start and would create capture gaps.
- Running separate programs for pair0, pair1, etc. would require replaying the same external waveform several times, which is not valid for a logic analyzer.

RAM-to-RAM `bitscrambler_loopback_run()` exists, but it claims TX+RX Bitscrambler channels and is a post-processing transaction. It cannot run concurrently with the live PARLIO RX Bitscrambler, and it still emits a stream, not arbitrary byte scatter. Using it for 8 pair columns would be similar in shape to the slow DMA2D gather route.

## Can the RX Bitscrambler directly output pair-major?

Likely not for a full block.

The current 16ch/4-sample program transforms 64 input bits:

```text
sample0[15:0], sample1[15:0], sample2[15:0], sample3[15:0]
```

into 8 pair bytes:

```text
pair0_4s, pair1_4s, ..., pair7_4s
```

That is a local bit permutation. Full pair-major layout requires delaying pair0 output across thousands of future groups or writing non-contiguous output addresses. The Bitscrambler program model is stream read/write and cannot randomly scatter output bytes into eight memory regions.

A possible sub-experiment is a larger micro-tile Bitscrambler program, for example trying to emit `pair0 bytes for several consecutive groups, then pair1...` inside one local tile. The likely limit is Bitscrambler input-window depth: 16ch x 8 samples needs 128 bits of lookahead, while the existing 16ch program only uses 64 input bits. This needs a small feasibility test, not an assumption.

## PPA/DMA2D/encoder pipeline

Block-level pipeline is feasible:

```text
block N+1: PARLIO + RX Bitscrambler capture
block N:   PPA/DMA2D reorder
block N-1: CPU encoder
```

But at 40 MHz the current 32256-byte block covers about:

```text
4032 groups * 4 samples / 40 MHz = 403.2 us
```

Therefore, every stage must be under about `403 us/block` in steady state.

Measured facts:

- Narrow RGB565 PPA-only, `groups_per_row=2`: about `494-525 us/block`, too slow to keep up.
- Wider RGB565 PPA-only, `groups_per_row=63`: about `371 us/block`, potentially fast enough.
- Wider PPA full pipeline got slower because it exploded the stream count and frame headers.
- DMA2D column gather, 8 transactions per block: about `4068 us/block`, not viable.

## Best next routes

1. Test chained DMA2D gather in one transaction.

   Current DMA2D gather benchmark uses 8 M2M transactions per block. A linked-descriptor route with 8 TX/RX descriptor pairs and one enqueue could show whether transaction overhead dominates. If it remains far above PPA, discard DMA2D gather.

2. Test a larger Bitscrambler micro-tile program.

   Goal: improve encoder load locality without full block pair-major output. If hardware allows a larger 16ch window, output a tile like:

   ```text
   tile0: pair0 group0..k, pair1 group0..k, ...
   tile1: pair0 group(k+1).., ...
   ```

   This preserves local time continuity better than PPA row/lane streams and may reduce CPU gather cost. It will not produce full pair-major unless the tile is the full block, which is unrealistic.

3. Use wide PPA only if the frame format encodes tile-contiguous pair streams.

   Wider PPA has enough hardware throughput, but the current row/lane tokenization destroys compression structure. The frame format would need a tile-aware pair stream so host decode can restore time order without forcing CPU to build a full pair-major buffer.

4. True block pipeline after a winning layout is selected.

   Once reorder is under about `403 us/block` and encoder is under the same bound, combine:

   ```text
   RX/Bitscrambler block ring -> reorder ring -> encoder -> PSRAM byte ring
   ```

   PPA/DMA2D can overlap with CPU encode, but it cannot fix a single stage that is slower than the capture block interval.

## Conclusion

Multiple live Bitscrambler calls are not a practical solution. The more promising direction is a combined pipeline, but only after changing the intermediate layout so that PPA/DMA2D does not split pair time streams into too many independent encoder streams.

The highest-value experiments are:

1. DMA2D linked-descriptor gather benchmark.
2. Larger Bitscrambler micro-tile feasibility benchmark.
3. Wide-PPA tile-aware frame/encoder route.
