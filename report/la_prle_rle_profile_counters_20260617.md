# LA PRLE RLE Profile Counters - 2026-06-17

## Scope

This patch adds measurement only. It does not change:

- PARLIO/BitScrambler receive mode
- RAW/RLE selection policy
- PRLE frame protocol
- PSRAM block protocol
- USB endpoint policy
- direct-final PSRAM behavior

The goal is to answer whether the next 16ch 40MHz work should target the RLE
inner loop, RAW fallback extraction, frame compaction, or PSRAM staging cadence.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware Changes

Added two PRLE hot accumulators:

- `HBPROBE_LA_PRLE_HOT_PAIR_RLE_EMIT`
- `HBPROBE_LA_PRLE_HOT_PAIR_RAW_EMIT`

Added PRLE status fields:

| Field | Meaning |
|---|---|
| `profile_pair_rle_emit_count` | number of per-pair RLE emit attempts |
| `profile_pair_rle_emit_avg_us` / `max_us` | RLE emit timing |
| `profile_pair_rle_abort_count` | RLE attempts that fell back to RAW because output was not useful or failed |
| `profile_pair_raw_emit_count` | number of per-pair RAW fallback emits |
| `profile_pair_raw_emit_avg_us` / `max_us` | RAW pair extraction timing |
| `profile_pair_raw_entropy_count` | RAW emits caused directly by entropy precheck |
| `profile_group_raw_fast_count` | all-pair high-entropy group-raw fast frames |
| `profile_compact_memmove_count` | compact memmove count in mixed frame assembly |
| `profile_compact_memmove_bytes` | bytes moved by mixed frame compact path |

`hbprobe_la_prle_pair_encode_range()` was changed from one short-circuit
condition into an explicit sequence:

```text
entropy precheck
if not forced RAW:
    time RLE emit
    if RLE fails/aborts/not smaller:
        fall back to RAW
if RAW:
    time RAW pair extraction
```

This preserves the previous selection semantics while exposing the cost of each
step.

## Host Changes

`hbprobe_bulk.py` now parses the extended PRLE status packet:

```text
<IHH + 150 * uint32 + 12 * uint64>
```

It prints a new line:

```text
prle-rle-profile:
  rle_emit=<count> <avg>/<max>us
  rle_abort=<count>
  raw_emit=<count> <avg>/<max>us
  raw_entropy=<count>
  group_raw=<count>
  compact_moves=<count>
  compact_bytes=<bytes>
```

The Python format/key count check passed:

```text
fmt_size=704
key_count=165
```

## Build And Flash

Build command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: PASS.

Image:

```text
hbprobe.bin size 0x8abd0
app partition free 0x75430
```

Flash command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: PASS. The workflow used the existing vendor boot-ROM command, flashed
through `/dev/cu.usbmodem11101`, cleared the ROM download bit, and verified that
`la-status` responded after reboot.

Build warnings were pre-existing unused PSRAM benchmark variables in
`main.c`; this patch did not introduce new build failures.

## Hardware Smoke Test

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 10000000 \
  --active-channels 16 \
  --target-bytes 262144 \
  --psram-buffer-bytes 1048576 \
  --payload-bytes 193920 \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-chunk-size 65024 \
  --timeout-ms 10000
```

This was a short smoke test for status compatibility and counter function. It
was not a final 40MHz product performance test.

Result:

| Metric | Value |
|---|---:|
| raw overflow | 0 |
| encode overflow | 0 |
| psram overflow | 0 |
| frames | 8 |
| RLE frames | 8 |
| RAW frames | 0 |
| RLE emit count | 64 |
| RLE emit avg/max | 53 / 97 us |
| RLE abort count | 0 |
| RAW emit count | 0 |
| group raw fast count | 0 |
| compact memmove count | 64 |
| compact memmove bytes | 795 |
| entropy checks | 64 |
| entropy avg/max | 8 / 141 us |
| total avg/max | 936 / 1463 us |
| hot block interval at 10MHz | 1616 us |

The new host output line appeared correctly:

```text
prle-rle-profile: rle_emit=64 53/97us rle_abort=0 raw_emit=0 0/0us
raw_entropy=0 group_raw=0 compact_moves=64 compact_bytes=795
```

## Interpretation

This patch confirms the profiler can distinguish:

- entropy precheck cost
- actual RLE emit cost
- RLE abort/fallback count
- RAW extraction cost
- all-pair group-raw fast path count
- compact memmove work

For the smoke-test waveform, RLE emit was real work but not the whole encode
cost:

```text
RLE emit avg:       53 us per pair emit
pair encode avg:   500 us per frame
encode avg:        835 us per frame
total avg:         936 us per frame
```

So even on a low-entropy case, frame assembly, worker coordination, cache
invalidate, and staging still matter. For high-entropy 40MHz captures, this
same instrumentation should show whether the dominant cost is RAW extraction,
group-raw append/finalization, or block staging.

## Next Use

Run the same PRLE benchmark on the real 40MHz mixed/counter/gray/pwm test cases
and compare:

1. `profile_pair_rle_emit_count` versus `profile_pair_raw_emit_count`
2. `profile_pair_rle_abort_count`
3. `profile_pair_raw_entropy_count`
4. `profile_group_raw_fast_count`
5. `profile_compact_memmove_bytes`
6. existing `hot_stage_acquire/finalize/copy` and `hot_append`

Optimization decisions should be based on that split:

- high `rle_abort_count`: improve precheck or merge precheck prefix into RLE
  emit
- high `raw_emit_avg_us`: optimize pair RAW extraction or choose group-raw
  earlier
- high `compact_memmove_bytes`: replace fixed slots plus compact with exact
  two-pass frame layout
- high stage/finalize cost: tune PRLE block size and PSRAM staging cadence

## Commit Criteria

- Python host parse check: PASS
- Firmware build: PASS
- Flash: PASS
- Short hardware PRLE smoke test: PASS
