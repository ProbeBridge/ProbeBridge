# LA PRLE encoding priority pipeline update - 2026-06-18

## Context

The LA pipeline must prioritize encode work over USB work. USB can lag or be faked during backend tests, but encode delay causes raw block overflow and data loss.

This run kept USB priority below the encode path and used `--fake-usb-stream` only as a PSRAM-ring consumer. No USB task priority boost was used.

## Code changes

- Kept block-level dual encode workers enabled (`HBPROBE_LA_PRLE_BLOCK_PAIR_SPLIT=0`).
- Disabled compact output stage for direct block mode (`HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE=0`) so a high-entropy block can still fit a full raw fallback frame.
- Reduced full-frame active stage count to two stages. This keeps staging memory close to the old 6 x 11KB compact-stage budget.
- Changed direct block stage acquire from non-blocking to a bounded wait (`HBPROBE_LA_PRLE_BLOCK_NONBLOCK_STAGE_ACQUIRE=0`), avoiding transient stage starvation drops while DMA2D/fake USB returns a stage.
- Added capacity-aware pair/raw frame encoder helpers so future pair-split experiments cannot silently write past a smaller output stage.
- Added `hbprobe_bulk.py --no-active-status-poll` for PRLE bench runs, avoiding EP0 polling while capture is active.

## Test setup

Command pattern:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
python code\hbprobe\tools\hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 40000000 --active-channels 16 --seconds 3 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2 --no-active-status-poll --timeout-ms 12000
```

Logs:

- `capture/la_block_pair_split_20260618/pair_split_capacity_10m_1s.log`
- `capture/la_block_pair_split_20260618/pair_split_fullstage_40m_1s_fakeusb.log`
- `capture/la_block_pair_split_20260618/block_dual_fullstage_40m_1s_fakeusb.log`
- `capture/la_block_pair_split_20260618/block_dual_fullstage2_blocking_40m_1s_fakeusb.log`
- `capture/la_block_pair_split_20260618/block_dual_fullstage2_blocking_40m_3s_fakeusb.log`

## Results

Rejected pair-split result:

- Same-block pair-split exposed the previous compact-stage capacity bug.
- After capacity safety, 11KB compact stage produced `encode_overflow=618` on the current 40MHz counter input.
- With full-frame stage, pair-split avoided encode overflow but still could not sustain 40MHz: `raw_overflow=22168`, `total_avg=432us`, block interval `404us`.

Rejected block-level dual worker with non-blocking stage acquire:

- `raw_overflow=0`, so encode throughput was sufficient.
- `psram_overflow=10` and `stage_acq_fail=10`, caused by dropping blocks when no output stage was immediately free.

Accepted current baseline:

- Configuration: block-level dual worker, full-frame two-stage output, bounded stage acquire, fake USB consumer.
- 3-second 40MHz run:
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
  - `stage_acq_fail=0`
  - `direct_completed_blocks=7349`
  - `direct_encoded_blocks=7349`
  - `raw_bytes_encoded=237519680`
  - `encoded_rate=72.771 MB/s`
  - `written_rate=18.868 MB/s`
  - `usb_stream fake completed=477861376 bytes`
  - `usb_stream fake rate=135.389 MB/s`

## Conclusion

For the current backend test, block-level dual worker is the better no-overflow baseline than same-block pair-split. Same-block pair-split lowers per-block latency, but the worker wake/synchronization plus compaction still does not beat the 404us block interval on this data. Block-level dual worker has higher pipeline throughput and passed the 3-second 40MHz test with all overflow counters at zero.

USB is not the bottleneck in this run. Fake USB consumed PSRAM blocks fast enough; encode and stage scheduling were the critical paths.

## Next steps

1. Keep this as the current backend baseline for 40MHz x 16ch continuous tests.
2. Add a dedicated `quad-word`/4ch-u64 RLE benchmark before touching the live format.
3. Use channel entropy grouping (`phy_ch -> logic_ch`) to evaluate whether 4ch-u64 can reduce iterations without unacceptable compression loss.
4. Later, retest real USB streaming after encode no-overflow is stable, but do not raise USB priority above encode.
