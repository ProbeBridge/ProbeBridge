# LA Data Cache Miss Analysis - 2026-06-18

## Base

- Base commit: `5fc1112 report: analyze la hot code cache placement`
- Goal: answer whether data-cache miss behavior is good enough for the current LA/PRLE product path.
- Firmware change: none.

## Cache And Memory Facts

Current SDK configuration:

- L1 data cache line: `64 B`
- L2 cache size: `128 KB`
- L2 cache line: `64 B`
- `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` is disabled

Although the PRLE static buffers use `EXT_RAM_BSS_ATTR`, that macro expands to empty in this build. The current map places them in internal `.dram1.bss`, not PSRAM:

| Symbol | Address | Size | Placement |
| --- | ---: | ---: | --- |
| `s_prle_static_psram_stages` | `0x4ff44f80` | `0x10000` / 64 KB | internal `.dram1.bss` |
| `s_prle_static_frame` | `0x4ff54f80` | `0x9000` / 36 KB | internal `.dram1.bss` |
| `s_prle_static_direct_payload` | `0x4ff5df80` | `0x2f580` / 193920 B | internal `.dram1.bss` |

Therefore the current `direct-internal-pair` input side is actually internal RAM. It is not reading raw samples from PSRAM.

## Raw Read Path

The product candidate RLE kernel reads the 16ch/4s group-major raw block as pair lanes:

```c
const uint8_t *p = raw + pair;
value = p[0] | p[8] << 8 | ... | p[56] << 56;
p += 64;
```

For a `32320 B` raw block:

- one block is about `505` cache lines of 64 B
- each 64 B line contains eight 8-byte groups, and each group contains all 8 channel pairs
- one pair pass touches one byte per group, so each 64 B line is touched sparsely
- if one core processes several pairs sequentially, the same cache lines can be reused
- with two cores split by pair range, both cores scan the same raw block and likely duplicate line fills in their local L1D paths

This is not ideal, but it is probably not the main bottleneck:

- raw block is smaller than L2 and plausible for L1D reuse
- isolated internal-RAM RLE benchmarks have low max/avg jitter
- pair-u64 dual/entropy runs show enough isolated compute margin at 40MHz synthetic input

The raw read side can still be improved, but it is not the first suspect.

## Output And Staging Path

The full PRLE path has a much larger and more cache-hostile working set:

1. raw direct payload, about `32 KB` per block
2. `s_prle_frame`, up to `36 KB`
3. active PSRAM staging blocks, `32 KB` each, `64 KB` total static staging
4. PSRAM ring blocks, `65024 B` each

The append path still copies into staging:

```c
memcpy(stage->data + rel, src + src_off, chunk);
```

Then the writer task copies staging to PSRAM, using DMA2D when available:

```c
hbprobe_la_dma2d_copy_linear(..., src, s_prle_psram + write_offset, len);
```

When a PSRAM block becomes final, the code syncs the whole PSRAM block before USB can use it:

```c
esp_cache_msync(s_prle_psram + block_idx * s_prle_psram_block_bytes,
                hbprobe_la_cache_sync_len(s_prle_psram_block_bytes),
                ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_DIR_C2M);
```

This is the higher-risk data-cache path:

- large sequential writes dirty or evict many lines
- PSRAM ring blocks are larger than the raw block
- finalizing every ~65 KB block causes cache sync/writeback work
- group-raw frames are about `32368 B`, so a `65024 B` block finalizes frequently
- DMA2D reduces CPU copy time, but it does not make cache coherency free

## Timing Evidence

The group-raw fast path report already shows where time moved after removing pair-lane RAW extraction and compacting:

| Metric | 40MHz group-raw full run |
| --- | ---: |
| block realtime interval | `404 us` |
| pair encode avg | `471 us` |
| append avg | `868 us` |
| stage finalize avg | `530 us` |
| raw msync avg | `208 us` |

That profile does not look like an instruction-cache problem. It looks like data movement, staging, PSRAM writeback/sync, and queue cadence.

## Hardware Counters Available

ESP32-P4 register headers expose cache access counters even though this project does not yet wrap them:

- L1 DBUS counters:
  - `l1_dbus0_acs_hit_cnt`
  - `l1_dbus0_acs_miss_cnt`
  - `l1_dbus0_acs_conflict_cnt`
  - `l1_dbus0_acs_nxtlvl_rd_cnt`
  - `l1_dbus0_acs_nxtlvl_wr_cnt`
  - same for DBUS1
- L2 DBUS counters:
  - `l2_dbus0_acs_hit_cnt`
  - `l2_dbus0_acs_miss_cnt`
  - `l2_dbus0_acs_conflict_cnt`
  - `l2_dbus0_acs_nxtlvl_rd_cnt`
  - `l2_dbus0_acs_nxtlvl_wr_cnt`
  - same for DBUS1

Control registers exist:

- `l1_cache_acs_cnt_ctrl`
- `l2_cache_acs_cnt_ctrl`

So exact data-cache hit/miss measurement is feasible as a benchmark-only patch.

## Answer

Data-cache behavior is likely good enough for the inner RLE read loop, but not proven good enough for the full LA product path.

More precisely:

- raw input read side: probably acceptable, because it is internal RAM and the block fits within the configured L2 cache
- dual-core pair split: may duplicate cache line fills because both cores scan the same raw block
- frame/staging/output side: likely not good enough; this is where current timing shows excessive cost
- PSRAM block finalization and cache sync are likely larger problems than raw RLE load misses

## Recommended Next Patch

Add a benchmark-only cache-counter mode around the existing PRLE stages:

1. Clear and enable L1 DBUS0/1 and L2 DBUS0/1 counters.
2. Measure these scopes separately:
   - entropy precheck only
   - pair-u64 RLE emit only
   - group-raw copy to staging
   - stage to PSRAM DMA2D copy
   - final PSRAM block `esp_cache_msync`
3. Report:
   - L1 hit/miss/conflict
   - L1 next-level read/write
   - L2 hit/miss/conflict
   - L2 next-level read/write
   - cycles/us for each measured scope
4. Use the result to decide between:
   - direct frame append into staging
   - larger/better-aligned PSRAM block layout
   - reducing full-block cache sync frequency
   - worker split by raw block instead of by pair
   - L1/L2 preload or cache lock experiments

The optimization priority should stay on data movement and cache coherency, not instruction-cache placement.

