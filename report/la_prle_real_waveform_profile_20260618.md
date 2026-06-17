# LA PRLE real waveform profile - 2026-06-18

Base commit: `7a65db0 la: add prle rle profile counters`

This report records the first real-waveform profiling run after adding PRLE RLE hot-path counters. No firmware or host code was changed in this step.

## Goal

Evaluate whether the current 16-channel 40 MHz PRLE path has enough margin for realistic waveform mixes, and identify whether the bottleneck is the RLE compare loop itself or the frame generation pipeline around it.

The product target remains:

- high-rate LA is bounded capture, not guaranteed infinite streaming;
- PRLE is useful when it can keep up and reduce PSRAM/USB traffic;
- if entropy is too high, the product should use RAW/raw-buffer mode, stop when PSRAM is full, then upload preserved data;
- high-rate capture must fail cleanly instead of silently losing samples.

## Test Setup

Command family:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start --hw-kind <kind> --base-hz <hz>
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --target-bytes 1048576 \
  --psram-buffer-bytes 4194304 \
  --payload-bytes 193920 \
  --rx-clock external|internal \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --seconds 1 \
  --quiet
```

For source-clocked tests, the existing wiring is used:

- GPIO17 -> GPIO16: generated TX clock to LA RX clock input
- GPIO17 -> GPIO11 / LA15: sampled clock monitor
- GPIO26..33 -> GPIO39..46: D0..D7
- GPIO20 -> GPIO47: D8
- GPIO21 -> GPIO48: D9
- GPIO22 -> GPIO49: D10
- GPIO6 -> GPIO50: D11
- GPIO13 -> GPIO52: D12
- GPIO14 -> GPIO53: D13
- GPIO15 -> GPIO54: D14

Raw logs are under:

```text
capture/prle_rle_profile_20260618/
```

## Results

### 40 MHz density-mixedclk

Log: `capture/prle_rle_profile_20260618/density_mixedclk_40m.log`

| Field | Value |
|---|---:|
| raw_overflow | 229 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| raw_queue_high_watermark | 6 / 6 |
| frames encoded | 8 |
| RLE pair count | 32 |
| RAW pair count | 32 |
| RLE abort count | 0 |
| compression_ratio_x1000 | 1696 |
| block realtime interval | 404 us |
| encode avg / max | 2128 / 4445 us |
| total avg / max | 2667 / 6309 us |
| pair encode avg / max | 1351 / 2580 us |
| pair local avg / max | 760 / 1622 us |
| pair wait avg / max | 194 / 798 us |
| frame compact avg / max | 462 / 1173 us |
| append avg / max | 490 / 1568 us |
| PSRAM writer avg / max | 301 / 718 us |
| entropy precheck avg / max | 13 / 134 us |
| pair RLE emit avg / max | 139 / 565 us |
| pair RAW emit avg / max | 95 / 444 us |
| compact memmove bytes | 151275 |

### 40 MHz PWM/internal clock

Log: `capture/prle_rle_profile_20260618/pwm_internal_40m.log`

| Field | Value |
|---|---:|
| raw_overflow | 229 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| raw_queue_high_watermark | 6 / 6 |
| frames encoded | 9 |
| RLE pair count | 63 |
| RAW pair count | 9 |
| RLE abort count | 0 |
| compression_ratio_x1000 | 6901 |
| block realtime interval | 404 us |
| encode avg / max | 1861 / 3482 us |
| total avg / max | 2160 / 5199 us |
| pair encode avg / max | 1233 / 2125 us |
| pair local avg / max | 640 / 1208 us |
| pair wait avg / max | 161 / 933 us |
| frame compact avg / max | 329 / 763 us |
| append avg / max | 237 / 1313 us |
| PSRAM writer avg / max | 531 / 938 us |
| entropy precheck avg / max | 15 / 195 us |
| pair RLE emit avg / max | 97 / 363 us |
| pair RAW emit avg / max | 64 / 79 us |
| compact memmove bytes | 40851 |

### counter14clk / gray14clk

The PRLE benchmark did not start while the PARLIO TX counter/gray source was active.

Observed cases:

| Pattern | Base clock | Result |
|---|---:|---|
| counter14clk | 40 MHz | control transfer failed with `USBError: [Errno 32] Pipe error` |
| gray14clk | 40 MHz | control transfer failed with `USBError: [Errno 32] Pipe error` |
| gray14clk | 20 MHz | control transfer failed with `USBError: [Errno 32] Pipe error` |

This happens before PRLE runtime counters are produced. Since `density-mixedclk` uses a 2048B TX pattern and starts correctly, while counter/gray use a 32768B TX pattern and fail, the most likely cause is setup-time internal DMA RAM/resource pressure or an unreported start-path allocation/configuration error. This should be fixed separately by returning a structured start error instead of stalling the USB control request.

## Bottleneck Analysis

The current RLE implementation is not failing because the primitive operation is expensive. Comparing adjacent `u64` words is cheap. The measured cost is dominated by the surrounding mixed-frame pipeline:

1. `hot_pair_encode_avg_us` is 1233-1351 us per 32,320B block, already 3.0x-3.3x the 404 us realtime window.
2. `hot_frame_compact_avg_us` is 329-462 us. The current fixed pair-slot layout followed by compacting `memmove` is itself close to or above one full realtime block interval.
3. `hot_append_avg_us` is 237-490 us. PSRAM block acquisition/copy/finalization is not free even without USB streaming.
4. `profile_pair_rle_abort_count` is 0 in the tested cases, so wasted RLE attempts are not the immediate problem here.
5. `entropy_precheck_avg_us` is only 13-15 us. It is not the bottleneck.
6. `profile_pair_rle_emit_avg_us` is 97-139 us per emitted pair, while total pair encode time is much larger. This suggests the encoder around the core RLE loop still has avoidable overhead.

For 40 MHz x 16ch with 32,320B raw blocks, the available per-block window is about 404 us. The current PWM case takes about 2160 us total, and the mixed case takes about 2667 us total. That is roughly 5.3x-6.6x over budget.

## Is The RLE Code Already Optimal?

No, but the next gain should not come from micro-optimizing only the `u64 == previous` comparison.

The likely high-value optimizations are:

1. Remove fixed slot + compact `memmove`.
   Generate exact-size pair payloads into a per-block scratch layout, then concatenate once, or reserve output ranges with prefix sizes. This directly attacks the 329-462 us compact cost and reduces memory traffic.

2. Merge entropy precheck and RLE scan where practical.
   The precheck is cheap, but it is still another read pass. For low-risk implementation, keep the current precheck for policy and add a fast path for obviously RAW/high-entropy pairs.

3. Reduce pair worker synchronization overhead.
   `pair_wait_avg_us` is 161-194 us. That is too high for a 404 us realtime budget. A persistent worker loop with lighter signaling or static work partitioning may help.

4. Avoid PSRAM staging copies in the hot path.
   Current append/stage/writer cost is hundreds of microseconds. The PSRAM block model should remain 65,024B for USB throughput, but PRLE block assembly should reduce intermediate copies before that block.

5. Add a production governor.
   If PRLE falls behind, high-rate LA should switch to direct RAW/raw-buffer bounded mode and stop when PSRAM is full, rather than continuing until internal direct payload is overwritten.

## Product Implication

The tested PRLE path is not yet suitable for guaranteed 40 MHz x 16ch realtime compression. Even strongly compressible PWM still overflows because the encoder total time is several times the block window.

The direct raw-buffer path remains the reliable high-rate bounded capture path. PRLE should be treated as an adaptive optimization that is enabled only when measured entropy and encoder backlog show it can keep up.

## Recommended Next Step

Do not tune the `u64` compare loop first. The next patch should target frame construction overhead:

- remove or sharply reduce `profile_compact_memmove_count/profile_compact_memmove_bytes`;
- keep the 65,024B PSRAM/USB segment size unchanged;
- emit mixed RAW/RLE pair payloads into a structure that can be finalized without a full compact pass;
- add a structured start-error report for PRLE when PARLIO TX pattern source is active, so counter/gray profiling failures are diagnosable.

Build status: not run in this step because no code was changed.

