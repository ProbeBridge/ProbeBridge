# LA PRLE high-speed continuity validation

Date: 2026-06-19

Base commit: `94bcd9a la: align prle direct blocks to parlio nodes`

## Goal

Validate whether the PRLE product path remains sample-continuous after aligning the direct PRLE block size to the PARLIO/GDMA partial node size.

Path under test:

- hardware Gray16 source
- external RX clock: GPIO17 -> GPIO16
- PARLIO RX + BitScrambler
- direct internal block mode
- dual-worker pair-u64 PRLE encoder
- PSRAM PRLE block ring
- two LA USB IN endpoints
- host PRLE decode + Gray16 continuity check

No firmware code was changed in this task.

## Commands

Common PRLE command shape:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge pos \
  --sample-rate <rate> --active-channels 16 \
  --target-bytes <target> --payload-bytes <payload> \
  --psram-buffer-bytes 31457280 \
  --stream-usb --stream-ep-count 2 \
  --stream-chunk-size 65024 --stream-timeout-ms 1000 \
  --stream-drain-seconds 1 --no-active-status-poll \
  --validate-prle-continuity --counter-kind gray16 --discard-samples 512 \
  --timeout-ms 30000 --quiet
```

The hardware pattern source was started with:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind gray16 --base-hz <rate> --timeout-ms 10000 --quiet
```

## Results

| Rate | Payload | Target | Result | Overflow | Continuity |
| --- | ---: | ---: | --- | --- | --- |
| 10 MHz | 64512 B, 2 blocks | 1 MiB | pass | raw=0, encode=0, psram=0 | bad=0, jumps=0 |
| 20 MHz | 64512 B, 2 blocks | 1 MiB | fail | raw=0, encode=0, psram=0 | bad=157, jumps=146 |
| 20 MHz | 96768 B, 3 blocks | 1 MiB | pass | raw=0, encode=0, psram=0 | bad=0, jumps=0 |
| 40 MHz | 96768 B, 3 blocks | 1 MiB | fail | raw=115, encode=0, psram=0 | bad=436, jumps=427 |
| 40 MHz | 96768 B, 3 blocks | 128 KiB | fail | raw=0, encode=0, psram=0 | bad=4, jumps=4 |

Direct raw-buffer controls:

| Rate | Path | Result |
| --- | --- | --- |
| 20 MHz | direct PSRAM raw buffer, no PRLE | pass, `bad=0`, `rx_overflow=0` |
| 40 MHz | direct PSRAM raw buffer, no PRLE | pass, `bad=0`, `rx_overflow=0` |

This confirms that the 20/40 MHz failures are not caused by the Gray16 source, GPIO wiring, RX clock, or BitScrambler front end.

## Key observations

### 10 MHz

The aligned 32256-byte block size works cleanly:

```text
direct_block_count=2
frames=32
samples=516096
raw_overflow=0
encode_overflow=0
psram_overflow=0
continuity: bad=0 duplicates=0 jumps=0
```

Worker timing:

```text
block_interval_us=1612
total_avg/max=631/1142 us
encode_avg/max=556/609 us
```

There is enough margin.

### 20 MHz

With a 2-block direct payload, PRLE had no overflow counters but decoded discontinuities:

```text
direct_block_count=2
raw_overflow=0
encode_overflow=0
psram_overflow=0
continuity: bad=157 jumps=146
```

After increasing the direct payload to 3 blocks, the same 20 MHz test passed:

```text
direct_block_count=3
frames=32
samples=516096
raw_overflow=0
encode_overflow=0
psram_overflow=0
continuity: bad=0 duplicates=0 jumps=0
```

This points to direct internal DMA slot reuse/ownership margin rather than PRLE frame format or host decode.

### 40 MHz

At 40 MHz with 3 blocks, sustained 1 MiB capture failed:

```text
direct_block_count=3
raw_overflow=115
direct_overwrite_risk_count=115
raw_queue_high_watermark=3/3
continuity: bad=436 jumps=427
```

The timing explains the failure:

```text
block_interval_us=403
total_avg/max=769/1499 us
worker0 total avg/max=706/1166 us
worker1 total avg/max=850/1499 us
```

With 3 direct blocks, the same DMA slot is reused after roughly:

```text
3 * 403 us = 1209 us
```

Worker max time can exceed that, so the encoder can read a block while DMA has already wrapped back into the same slot.

The short 128 KiB 40 MHz capture still showed continuity errors even without overflow counters:

```text
raw_overflow=0
encode_overflow=0
continuity: bad=4 jumps=4
```

That suggests the current overwrite-risk counter does not catch every unsafe ownership case. The product path needs stronger ownership/deeper buffering before 40 MHz PRLE can be called reliable.

### 4-block payload start issue

Trying 20 MHz with a 4-block payload (`129024` bytes) while the Gray16 hardware source was active repeatedly failed during PRLE start with a USB EP0 pipe error. Device status remained readable afterward, so the device did not crash. This needs separate start-path diagnostics, but it was not required to prove that 3 blocks fix 20 MHz continuity.

Likely causes:

- internal DMA heap/resource pressure while the hardware pattern source owns its TX DMA buffer
- PRLE start path not reporting allocation/setup failure cleanly over status
- USB control transfer being interrupted by a failed or long-running start handler

## Interpretation

The previous 32256-byte block alignment fix is valid and necessary, but not sufficient for higher rates.

Current limits:

- 10 MHz works with 2 direct internal blocks.
- 20 MHz needs at least 3 direct internal blocks.
- 40 MHz does not have enough real-time margin with 3 direct internal blocks.

The front end can capture 40 MHz Gray16 correctly in direct raw-buffer mode. The remaining issue is PRLE product-path ownership/timing:

- direct internal app-owned DMA slots are reused too quickly at 40 MHz
- worker encode + PSRAM write/cache sync can exceed slot reuse interval
- current overwrite/overflow counters do not cover every continuity-risk window

## Product impact

For product behavior:

- 20 MHz mixed PRLE is feasible with at least 3 internal direct blocks.
- 40 MHz PRLE cannot yet be advertised as continuous real-time compressed capture on the current direct-internal implementation.
- 40 MHz raw-buffer bounded burst remains valid, because direct PSRAM raw capture passes without PRLE.

## Recommended next patch

1. Statically reserve a deeper internal DMA direct-block pool for LA product mode.
   - Minimum for 20 MHz: 3 blocks.
   - Practical target for 40 MHz: at least 5 to 6 blocks, if internal RAM can be reserved.

2. Harden ownership accounting.
   - Track producer slot generation.
   - Worker must verify slot generation before and after encode.
   - Count and report stale/overwritten slot reads, not just ISR queue overflow.

3. Fix PRLE start error reporting.
   - 4-block payload start should return a status error instead of surfacing as host USB pipe error.

4. Retest 40 MHz after deeper static direct-block allocation.
   - Target 128 KiB first.
   - Then 1 MiB.
   - Then product 30 MB PSRAM ring fill behavior.

