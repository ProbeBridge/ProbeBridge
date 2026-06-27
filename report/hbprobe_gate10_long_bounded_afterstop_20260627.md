# HBProbe Gate 10: PRLE after-stop bounded readout and 40MHz pressure boundary

Date: 2026-06-27

## Scope

Gate 10 validated the product PRLE path with:

- TX: P4 testbench `counter16`, drive strength data=1 clk=1.
- RX: HBProbe P4, PARLIO external clock on GPIO16, negative-edge sample.
- Path: PARLIO RX -> BitScrambler -> 5 raw sample blocks -> dual PRLE workers -> DMA2D/PSRAM -> after-stop USB stream.
- Host validation: PRLE decode, block sequence checks, counter continuity, and counter BER.

The retained firmware is the Gate 9 full-stop policy build. A temporary raw-ring threshold experiment was tested and then removed.

## Key Finding

At 40MHz external counter16, the current 5-block raw ring reaches the protective `raw_ring_pressure` stop before it can build a long PSRAM window, even with 4, 8, or 10 active channels. The saved data is valid and uploads correctly after stop, but the capture is short.

The limiting condition is raw-block release latency. A 40MHz 16-bit PARLIO input is 80MB/s; one 32256-byte raw block arrives every about 403us. With two workers, each worker must release a block in roughly 806us or less, with startup/jitter margin. Current measured total release times at 40MHz are about 1.09ms to 1.36ms average, so the 5-slot ring drains too slowly.

## Results

| Test | Result | Blocks / frames | Stop reason | Raw HWM | Overflows | Continuity / BER |
| --- | --- | ---: | --- | ---: | --- | --- |
| 40MHz, 16ch default/all-RAW | bounded stop | 2 PRLE / 4 frames | `raw_ring_pressure` | 3/5 | raw=0 enc=0 psram=0 | ok, BER=0 |
| 40MHz, 10ch MIX | bounded stop | 2 PRLE / 4 frames | `raw_ring_pressure` | 3/5 | raw=0 enc=0 psram=0 | ok, BER=0 |
| 40MHz, 8ch MIX | bounded stop | 2 PRLE / 4 frames | `raw_ring_pressure` | 3/5 | raw=0 enc=0 psram=0 | ok, BER=0 |
| 40MHz, 4ch MIX | bounded stop | 2 PRLE / 4 frames | `raw_ring_pressure` | 3/5 | raw=0 enc=0 psram=0 | ok, BER=0 |
| 20MHz, 10ch MIX control | bounded stop | 122 PRLE / 722 frames | `psram_low_free` | 2/5 | raw=0 enc=0 psram=0 | ok, BER=0 |

40MHz safe-threshold details:

- 16ch: 64512 decoded samples, 0 continuity errors, 0 bit errors / 1032192 bits.
- 10ch: 64512 decoded samples, 0 continuity errors, 0 bit errors / 645120 bits.
- 8ch: 64512 decoded samples, 0 continuity errors, 0 bit errors / 516096 bits.
- 4ch: 64512 decoded samples, 0 continuity errors, 0 bit errors / 258048 bits.

20MHz bounded-full control details:

- `psram_low_free` stop at sequence 120, block 123.
- 722 direct raw blocks completed and encoded.
- 122 PRLE blocks uploaded after stop, ready/submit/complete sequence 0..121 with no missing/error/duplicate counts.
- 11644416 decoded samples.
- Counter continuity: 0 bad, 0 jumps, 0 duplicates.
- BER: 0 bit errors / 116444160 bits.
- Device rates: observed 39.65MB/s, encoded raw 39.08MB/s, written 11.32MB/s.
- Encoder timing: encode avg/max 303/900us, total avg/max 839/1599us, DMA2D/PSRAM avg/max 52/488us.

## Temporary Threshold Experiment

I tested changing the raw pressure limit from `raw_block_count - 2` to `raw_block_count - 1`, allowing raw pending 4/5 instead of stopping at 3/5.

Result on 40MHz 10ch MIX:

- Captured 13 frames instead of 4.
- `raw_queue_high_watermark=4/5`.
- No explicit raw/encode/psram overflow was reported.
- But decoded counter data was corrupted: 26 continuity jumps, 5760 sample errors, 8520 bit errors, BER about 4063ppm.

Conclusion: 4/5 pending is already past the safe reuse boundary for the 5-slot raw ring. The temporary change was reverted, and the device was rebuilt/flashed with the Gate 9 safe threshold.

## Pitfalls

- `direct_overwrite_risk_count` is used for the protective raw-ring stop, not just a post-fact overflow. At the safe threshold it indicates the stop was requested before raw data corruption.
- The 40MHz product path can return `bounded_full` from the host perspective because saved data is valid, but the reason must be inspected. `raw_ring_pressure` means capture depth was limited by raw ring pressure, not PSRAM capacity.
- Extending the raw pending threshold is not a valid optimization. It can make the capture longer while silently corrupting decoded samples.
- The after-stop stream path itself is working: the 20MHz test reached PSRAM low-free and uploaded all finalized PRLE blocks with sorted sequence integrity and BER=0.

## Artifacts

Directory: `artifacts/gate10_long_bounded_20260627/`

Key files:

- `smoke_counter16_40m_afterstop.json`
- `bounded10ch_mix_counter16_40m_afterstop_safe.json`
- `bounded8ch_mix_counter16_40m_afterstop.json`
- `bounded4ch_mix_counter16_40m_afterstop.json`
- `bounded10ch_mix_counter16_20m_afterstop.json`
- `bounded10ch_mix_counter16_40m_afterstop_patch.json` records the reverted unsafe threshold experiment.

## Next Gate Recommendation

Focus on making the 40MHz path release raw blocks fast enough, or increasing safe raw-ring depth:

1. Profile the per-block total release path at 40MHz with hot counters enabled, especially worker wakeup/scheduling, stage acquisition/finalization, DMA2D wait, and PSRAM writer completion.
2. Reduce the end-to-end raw block hold time below about 806us per worker for 40MHz 16-bit input, with margin.
3. If timing cannot be reduced enough, evaluate whether additional raw blocks can fit in internal RAM without harming stage buffers or USB/DMA descriptors.
4. Re-run 40MHz 10ch MIX and 16ch policy captures after the release-time or raw-depth change. Passing criteria should include `raw_queue_high_watermark < threshold`, no overflows, sequence 0..N complete, continuity ok, and BER=0.
