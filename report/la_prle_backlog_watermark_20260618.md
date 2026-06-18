# LA PRLE backlog watermark report - 2026-06-18

## Goal

Move CH2/GPIO32 from PSRAM finalize timing to an encode-upstream backlog watermark so external LA can show whether the direct PARLIO RX block ring is near overflow.

## Marker map

- CH0 / GPIO26: PARLIO partial callback / direct queue work.
- CH1 / GPIO27: PRLE worker0 active.
- CH2 / GPIO32: direct block backlog watermark.
- CH3 / GPIO33: PRLE worker1 active.
- CH4 / GPIO48: start trigger/window.

The watermark uses `direct_completed_blocks - direct_encoded_blocks`. The direct ring has 6 blocks in the current benchmark. CH2 is asserted when backlog reaches half ring or higher (`>= 3/6`).

## Build and flash

Build and flash completed on COM23.

```text
hbprobe.bin size: 0x9b4d0 bytes
app partition free: 0x64b30 bytes (39%)
```

## Captures

Capture directory:

```text
capture/la_prle_watermark_20260618/
```

Important files:

```text
la_prle_fake_30m_watermark_ch2half_ch4trig_20260618_120932.sr
la_prle_fake_30m_watermark_ch2half_ch4trig_20260618_120932.dsl
la_prle_fake_40m_watermark_ch2half_ch4trig_20260618_121125.sr
la_prle_fake_40m_watermark_ch2half_ch4trig_20260618_121125.dsl
```

## Results

30 MHz x16, 1 s:

```text
observed_rate: 53.919 MB/s
encoded_rate: 48.479 MB/s
raw_queue_high_watermark: 6/6
raw_overflow: 16336
direct_overwrite_risk_count: 16336
worker0/worker1 blocks: 993/687
worker0 encode avg/max: 1028/2558 us
worker1 encode avg/max: 1463/2282 us
CH2 edges: 9 in analyze_edges output
CH2 PWM summary: n=4 min=19.206% median=79.631% avg=68.690% max=96.292%
```

40 MHz x16, 1 s:

```text
observed_rate: 71.618 MB/s
encoded_rate: 44.400 MB/s
raw_queue_high_watermark: 6/6
raw_overflow: 22200
direct_overwrite_risk_count: 22200
worker0/worker1 blocks: 970/572
worker0 encode avg/max: 1058/2236 us
worker1 encode avg/max: 1764/2428 us
CH2 edges: 1 in analyze_edges output
```

At 40 MHz, CH2 rises once and stays asserted for the rest of the visible capture window. This means the upstream direct block backlog reaches the warning threshold and does not recover.

## Interpretation

The 30/40 MHz failures are not primarily caused by fake USB or PSRAM submit. Fake USB stream completion rate remains above the encoded output rate, and PSRAM/cache-sync times are much smaller than PRLE encode time. The direct RX ring reaches 6/6 backlog and overflows because the two CPU cores cannot finish PRLE encode fast enough for the incoming 30/40 MHz x16 data rate.

The worker distribution is not perfectly balanced, but both cores are already very busy at 30/40 MHz. Queue distribution is therefore a secondary optimization. It may improve utilization margin, but it cannot close the large gap between 40 MHz input (~71.6 MB/s observed) and current encoded raw throughput (~44.4 MB/s).

## Next direction

1. Stop optimizing marker/queue mechanics for now; they are diagnostic, not the main bottleneck.
2. Build a faster encode path for real LA data:
   - reduce PRLE per-block overhead and entropy precheck cost;
   - specialize the 16ch counter/LA layout hot loop;
   - evaluate raw passthrough fallback when RLE is not profitable;
   - move from per-block full-frame encode to streaming/chunked encode so the direct RX ring does not need to wait for full block completion.
3. If compression cannot keep up for high-entropy patterns, treat 40 MHz x16 as a raw bandwidth case and rely on USB/PSRAM buffering rather than CPU RLE.
4. Keep CH2 watermark as the default backlog marker for later pipeline changes. A successful optimization should make CH2 pulse briefly or stay low at target rates.

## Conclusion

CH2 backlog watermark is working and shows the actual bottleneck. At 30/40 MHz x16 the direct RX ring fills to 6/6 and overflows because PRLE encode throughput is below input throughput. The next useful work is encode-path redesign or adaptive raw passthrough, not more worker marker tuning.
