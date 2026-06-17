# LA PRLE Cache Counter Probe

Date: 2026-06-18
Base commit: `19077ba report: analyze la data cache pressure`

## Goal

Add benchmark-only cache counter instrumentation for the PRLE hot path so we can separate:

- raw input scan / entropy precheck cache behavior
- pair-u64 RLE emit cache behavior
- RAW emit cache behavior
- internal staging copy behavior
- DMA2D/PSRAM writer behavior
- final PSRAM cache sync behavior
- group-raw append behavior

Normal LA streaming, PRLE compression policy, BitScrambler program, USB aggregation, and LA frame protocol were not intentionally changed.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Firmware:

- Added explicit `--cache-counters` control through PRLE bench selector `6`.
- Default is disabled; the host always writes selector `6` as `0` unless `--cache-counters` is passed.
- Added direct ESP32-P4 `CACHE` register access for L1/L2 DBUS0/DBUS1 counters:
  - L1 hit/miss
  - L2 hit/miss
  - L2 next-level read/write
- Added compact PRLE status fields for 7 scopes:
  - `entropy`
  - `rle_emit`
  - `raw_emit`
  - `stage_copy`
  - `psram_writer`
  - `final_msync`
  - `group_raw_append`
- PRLE status packet grows from 812 bytes to 1016 bytes, still under 1024 bytes.
- Counter accumulation uses relaxed atomic adds because pair emit can run on two cores.

Host:

- Updated `LA_PRLE_BENCH_FMT` from `I * 177` to `I * 228`.
- Added matching status keys.
- Added `--cache-counters`.
- Added `prle-cache` / `prle-cache-scope` summary lines with hit/miss and hit_x1000.

## Build

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: pass.

Firmware was flashed with:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: pass; board returned to HBProbe app and `la-status` was readable.

## Cache Counter Smoke Test

Command:

```bash
/opt/homebrew/opt/python@3.14/bin/python3.14 code/hbprobe/tools/hbprobe_bulk.py \
  la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --seconds 0.03 \
  --target-bytes 2359296 \
  --payload-bytes 193920 \
  --psram-buffer-bytes 4194304 \
  --cache-counters \
  --quiet \
  --timeout-ms 10000
```

Key result:

| Scope | Count | L1 hit/miss | L1 hit x1000 | L2 hit/miss | L2 ext rd/wr |
|---|---:|---:|---:|---:|---:|
| entropy | 96 | 217043 / 10052 | 955 | 12 / 0 | 0 / 0 |
| rle_emit | 96 | 1103208 / 143709 | 884 | 148 / 0 | 0 / 0 |
| raw_emit | 0 | 0 / 0 | 0 | 0 / 0 | 0 / 0 |
| stage_copy | 12 | 23141 / 274 | 988 | 0 / 0 | 0 / 0 |
| psram_writer | 2 | 13689 / 30512 | 309 | 22 / 162 | 2 / 2 |
| final_msync | 1 | 113 / 0 | 1000 | 0 / 0 | 0 / 0 |
| group_raw | 0 | 0 / 0 | 0 | 0 / 0 | 0 / 0 |

Important caveat:

- This run intentionally enabled hardware counter reads in hot scopes.
- The register-read overhead is large enough to perturb the 40MHz PRLE run.
- The test completed as a diagnostics run, but it produced `raw_overflow=594`.
- Therefore this result proves the counter path works; it should not be used as a normal performance number.

## Normal Streaming Regression

Command:

```bash
/opt/homebrew/opt/python@3.14/bin/python3.14 code/hbprobe/tools/hbprobe_bulk.py \
  la-capture --sample-rate 5000000 --seconds 0.3 --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
|---|---:|
| `rx_overflow` | 0 |
| `comp_overflow` | 0 |
| `usb_overflow` | 0 |
| `raw_ring_high_watermark` | 3 / 4 |
| `comp_ring_high_watermark` | 32 / 32 |
| `raw_direct_pack_avg/max` | 66 / 226 us |
| PC observed throughput | 11.38 MB/s |

Normal 5MHz streaming still completed without overflow. The comp queue high watermark still reached 32/32, which is pre-existing queue-pressure behavior and not caused by the cache-counter path.

## Interpretation

- Entropy and RLE read paths mostly hit in L1 after the first few cache lines. L2 external reads were effectively zero in this smoke run.
- `psram_writer` is different: it has poor L1 hit rate and visible L2 miss / external access counters. That matches the current hypothesis that staging-to-PSRAM / DMA2D / sync behavior is more cache-sensitive than the inner RLE compare loop.
- Because counters are global DBUS counters, each scoped delta can include concurrent task traffic during the measured window. The numbers are useful for direction and relative diagnosis, not cycle-exact attribution.

## Recommended Next Step

Use this probe sparingly for short focused runs. For product performance optimization, continue using low-overhead tick timing by default, then enable `--cache-counters` only on one scope at a time if we need deeper cache behavior.

The next optimization target remains the backend path around PSRAM writer / sync and block scheduling, not the inner RLE compare loop.
