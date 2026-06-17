# LA PRLE group-raw fast path, 2026-06-17

## Scope

Base commit: `846fcd4 la: add prle entropy precheck`.

This patch adds a fast frame format for the direct-internal-pair PRLE path when every 2-channel pair is classified as high entropy by the per-pair precheck. It also fixes PRLE start failure cleanup and changes start order so PARLIO/GDMA is created before PRLE worker/task stacks consume internal RAM.

Changed files:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

New PRLE pair-frame flag:

- `HBPROBE_LA_PRLE_PAIR_FRAME_FLAG_GROUP_RAW_16CH_4S = 0x00000004`

When `entropy_raw_force_mask == all_pairs_mask`, firmware now emits:

- normal 48-byte PRLE pair-frame header
- raw payload exactly matching the BitScrambler 16ch/4s group-major block
- no channel headers
- no pair-lane RAW extraction
- no pair worker
- no frame compact pass

The host decoder recognizes this flag and decodes the raw 16ch/4s group-major payload directly to sigrok logic bytes.

PRLE start reliability fix:

- Failure after partial PRLE start now calls a cleanup helper.
- Cleanup stops PARLIO/BitScrambler, stops encode task, deletes stop task, destroys pair workers, stops PSRAM writer, releases PRLE buffers, and resets `bench_mode`.
- PARLIO/GDMA creation now happens before writer/worker/encode/stop task creation to reduce internal heap pressure during descriptor setup.

## Build And Flash

- Build command: `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
- Result: PASS.
- Image size: `0x8a790`; app partition free: `0x75870`.
- Flash command: `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
- Result: PASS.

## Test Results

Raw logs are under `capture/prle_group_raw_fast_20260617/`.

| Case | path | raw overflow | pair avg/max | compact avg/max | append avg/max | total avg/max |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 10MHz mixed | mixed pair RLE/RAW | 0 | 570 / 2070us | 173 / 243us | 182 / 1007us | 1091 / 2372us |
| 20MHz mixed | mixed pair RLE/RAW | 176 | 687 / 1299us | 213 / 344us | 243 / 1290us | 1360 / 2476us |
| 40MHz mixed | group raw fast path | 229 | 471 / 1056us | 0 / 0us | 868 / 2808us | 1726 / 4267us |
| 40MHz short decode | group raw fast path | 10 | 341 / 1092us | 0 / 0us | 533 / 1561us | 1156 / 3430us |

The short decode run wrote:

- `capture/prle_group_raw_fast_20260617/mixed_40m_external_group_raw.sr`

Host decode result:

- `blocks=3`
- `frames=6`
- `samples=96960`
- `sample_rate=40000000`

## Comparison

Previous 40MHz after entropy precheck:

- `pair_encode_avg_us = 1064`
- `frame_compact_avg_us = 438`
- `append_avg_us = 559`
- `total_avg_us = 2413`
- `raw_overflow = 229`

Current 40MHz group-raw full run:

- `pair_encode_avg_us = 471`
- `frame_compact_avg_us = 0`
- `append_avg_us = 868`
- `total_avg_us = 1726`
- `raw_overflow = 229`

The group-raw fast frame removes pair-lane extraction and compacting, but the stream still does not meet the 40MHz realtime block interval of about 404us. The dominant cost moved to append/staging/finalization.

## Current Bottleneck

At 40MHz group raw:

- `hot_block_interval_us = 404`
- `hot_pair_encode_avg_us = 471`
- `hot_append_avg_us = 868`
- `hot_stage_finalize_avg_us = 530` in the full run
- `hot_raw_msync_avg_us = 208`

The remaining path still copies:

1. direct internal PARLIO payload to `s_prle_frame` for the group-raw frame payload
2. frame payload from `s_prle_frame` into 65024B PSRAM/USB staging
3. staging to PSRAM via DMA2D

Because a group-raw frame is about 32368B, each 65024B block carries two frames and finalizes frequently. The append/finalize path is now the primary target.

## Regression Notes

- 10MHz mixed remains clean.
- Normal `la-capture --sample-rate 5000000` still fails at control start with `last_error=0x101`; this is the existing normal LA start reliability issue, not fixed by this patch.
- PRLE start failure cleanup was improved because a failed PRLE start could previously leave internal RAM allocated and `bench_mode=7` stale.

## Recommendation

Next patch should implement scatter/direct append for group-raw frames:

1. Write the 48-byte group-raw header directly into the active PSRAM block stage.
2. Copy the raw internal payload directly into the active stage, bypassing `s_prle_frame`.
3. Avoid finalizing every two frames if a larger block or multi-frame block layout can be used without hurting USB IN throughput.
4. Re-profile 40MHz; target is to reduce `append_avg_us` and `stage_finalize_avg_us` first.

Further optimization after scatter append:

- tune direct block size so group-raw frames align better with 65024B USB blocks
- reduce or batch cache msync for direct payload if ownership permits
