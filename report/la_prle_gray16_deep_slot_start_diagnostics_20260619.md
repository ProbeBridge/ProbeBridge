# LA PRLE Gray16 4/5-Slot Start Diagnostics - 2026-06-19

## Context

Base commit: `53b1e47 docs: record prle high speed continuity validation`

Task: under the current local product wiring/profile, validate whether the PRLE
`direct-internal-block` path can use the deeper 4/5-block receive payload that
was used by earlier baselines, and locate the 4-block start `USB pipe error`.

Current local wiring/profile:

- Gray16 PARLIO TX data: `GPIO26..33, GPIO20, GPIO21, GPIO22, GPIO6, GPIO13, GPIO14, GPIO15, GPIO12`
- TX clock: `GPIO17`
- RX external clock: `GPIO16`
- PRLE mode: `direct-internal-block`
- RX sample edge: `pos`
- Stream path: two LA IN endpoints, `--stream-ep-count 2`, `--stream-chunk-size 65024`
- PSRAM product ring request: `31457280` bytes

## Commands

Pattern-active 4-slot:

```bash
/tmp/hb_run_prle_gray16_once.sh 20000000 129024 1048576 gray16_20m_4slot_rerun
```

Pattern-active 5-slot:

```bash
/tmp/hb_run_prle_gray16_once.sh 20000000 161280 1048576 gray16_20m_5slot_rerun
```

Pattern-inactive setup checks:

```bash
hbprobe_bulk.py la-hw-pattern-stop --timeout-ms 10000 --quiet
hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge pos \
  --sample-rate 20000000 --active-channels 16 \
  --target-bytes 131072 --payload-bytes <129024|161280> \
  --psram-buffer-bytes 31457280 \
  --stream-usb --stream-ep-count 2 \
  --stream-chunk-size 65024 --stream-timeout-ms 1000 \
  --stream-drain-seconds 0.1 --no-active-status-poll \
  --validate-prle-continuity --counter-kind gray16 --discard-samples 512 \
  --seconds 0.01 --timeout-ms 10000 --quiet
```

## Results

### Pattern-active start

The P4-generated Gray16 source starts successfully and reports `tx_bytes=131072`.
Both 4-slot and 5-slot PRLE starts fail at `REQ_LA_PRLE_BENCH_START` with a host
`USB pipe error`. Reading PRLE status immediately after the failed start shows
the firmware error is `last_error=257`, i.e. `ESP_ERR_NO_MEM`.

| Case | Payload | Direct Blocks | Pattern TX Bytes | PRLE Error | Partial Callbacks | PSRAM Blocks | Internal Free / Largest |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Gray16 20MHz 4-slot | 129024 | 4 | 131072 | 257 | 0 | 0 | 231280 / 172032 |
| Gray16 20MHz 5-slot | 161280 | 5 | 131072 | 257 | 0 | 0 | 231276 / 172032 |

Important observation: `partial_callback_count=0` and `psram_block_count=0`.
The failure happens before PARLIO receive callbacks start. This is setup-time
allocation failure, not capture overflow, channel mapping failure, or decoded
continuity failure.

### Pattern-inactive setup

With the Gray16 TX source stopped, the same 4-slot and 5-slot PRLE
configuration can start and stop cleanly. No samples are captured because there
is no external RX clock, so continuity is not meaningful in these runs. The
purpose of this check is setup validity only.

| Case | Payload | Direct Blocks | PRLE Error | PSRAM Block Layout | Internal Free / Largest |
| --- | ---: | ---: | ---: | --- | ---: |
| No-pattern 20MHz 4-slot | 129024 | 4 | 0 | 16448 x 1912 | 362432 / 303104 |
| No-pattern 20MHz 5-slot | 161280 | 5 | 0 | 16448 x 1912 | 362432 / 303104 |

This confirms 4/5-slot direct payload sizes are valid for PRLE itself. The
failing condition is the combined internal-DMA memory pressure of the
P4-generated Gray16 TX source plus PRLE block-worker setup.

## Code Path Notes

Relevant constants in `code/hbprobe/main/hbprobe_la.c`:

- `HBPROBE_LA_PRLE_ZC_BLOCK_BYTES = 32256`
- `HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_TARGET_COUNT = 5`
- `HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_MIN_COUNT = 2`
- `HBPROBE_LA_PRLE_ZC_FRAME_BYTES = 32768`
- `HBPROBE_LA_PRLE_PSRAM_BLOCK_HEADER_BYTES = 64`
- `HBPROBE_LA_PRLE_ZC_STAGE_BYTES = 64 + 32768 = 32832` because `HBPROBE_LA_PRLE_BLOCK_COMPACT_STAGE = 0`
- active output stages: 2

Direct block-worker PRLE allocates the raw receive payload from internal
DMA-capable RAM in `hbprobe_la_prle_bench_alloc_buffers()`:

- 4-slot: `32256 * 4 = 129024` bytes
- 5-slot: `32256 * 5 = 161280` bytes

After that, `hbprobe_la_prle_configure_psram_segments()` allocates two internal
DMA output stages of `32832` bytes each. The static fallback stages are
`32768` bytes, so the current `32832` stage cannot use the static fallback.

The Gray16 PARLIO TX self-test source allocates `131072` bytes of internal
DMA-capable payload. The code comments explain why this is intentionally not in
PSRAM: large PARLIO TX loop payloads from PSRAM were observed to repeat only
the first few samples on ESP32-P4.

Therefore the pattern-active memory demand is roughly:

- Gray16 TX payload: 131072 bytes
- PRLE 4-slot raw payload: 129024 bytes, or PRLE 5-slot raw payload: 161280 bytes
- PRLE output stages: `2 * 32832 = 65664` bytes
- plus DMA2D descriptors, queues, tasks, and normal firmware allocations

That exceeds the available contiguous internal DMA heap in this self-test
configuration. The same PRLE payload starts successfully when the Gray16 TX
payload is not allocated.

## Interpretation

The earlier 4/5-block baselines are not contradicted by this result. This local
test adds a heavy P4-generated Gray16 TX waveform source, which consumes an
extra 128 KiB internal DMA buffer. A real product capture from an external
target does not need that TX payload, so this particular start failure is a
self-test resource interaction.

The current host `USB pipe error` is misleading. The device returns STALL on
the vendor start command because firmware returns `ESP_ERR_NO_MEM`; reading
PRLE status reveals the real cause.

## Conclusions

- 4-slot and 5-slot PRLE direct payloads are valid and can start when the
  internal Gray16 TX source is inactive.
- With the current P4-generated Gray16 self-test source active, both 4-slot and
  5-slot fail before capture starts with `ESP_ERR_NO_MEM`.
- The failure is internal DMA RAM pressure/contiguous allocation pressure, not a
  pin mapping issue, not BitScrambler output corruption, and not runtime PRLE
  overflow.
- Product external-signal testing should be able to use the deeper slots if the
  self-test TX buffer is not present.

## Recommended Next Work

1. Add host-side PRLE start failure diagnostics: when start gets `USB pipe
   error`, immediately read PRLE status and print `last_error`,
   `direct_payload_bytes`, `direct_block_count`, and internal heap fields.
2. Fix self-test memory pressure:
   - make PRLE output staging fit the existing 32768-byte static fallback, or
   - reserve a static internal DMA pool for LA/PRLE, or
   - reduce/free the Gray16 TX source payload before PRLE start when external
     verification is not required.
3. Re-run decoded continuity with product target slot depth after the self-test
   memory pressure is removed.

## Build

No firmware or host source was changed in this task. Build was not run. The
hardware tests above were executed against the firmware at base commit
`53b1e47`.
