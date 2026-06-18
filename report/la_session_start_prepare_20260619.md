# LA Session Start Prepare

Date: 2026-06-19
Base commit: ff5f54d (`la: add soft cleanup before pattern validation`)

## Goal

Make LA product start paths clean up stale LA submodule state before each new
session, so validation does not require a full ESP32-P4 reset between runs.

This patch does not optimize the normal streaming pipeline, RLE encoder,
BitScrambler program, USB aggregation, or host frame protocol.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

## Implementation

Added `hbprobe_la_session_start_prepare()` as the shared session preflight path.
It performs:

- debug capture cleanup when active
- GPIO trigger disarm
- EP IN benchmark stop
- PRLE USB stream stop and idle wait
- optional pattern-source stop
- previous LA session stop when active or when an RX unit still exists
- word-RLE worker destruction
- PRLE benchmark buffer release
- LA USB idle wait
- optional normal stream buffer release
- optional raw-memory buffer release
- optional raw-memory setup diagnostics reset

Added `hbprobe_la_session_soft_reset()` and routed `HBPROBE_REQ_LA_RESET`
through it, replacing duplicated reset logic.

Updated these start paths to use the shared preflight:

- normal LA streaming start
- PRLE benchmark/start path
- raw-memory/direct-DMA benchmark start path

Capture starts deliberately pass `stop_pattern_sources=false`. Product
validation starts internal pattern sources before LA capture, so a capture start
must not stop the pattern generator. Full LA reset still stops pattern sources.

Raw-buffer and PRLE starts use `reset_raw_mem_setup=false` so host-configured
sample clock, target bytes, RX bytes, and direct-buffer parameters survive the
preflight.

## Verification

Build and flash:

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
  passed
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
  passed

Default no-reset Gray16 trigger capture:

| Sample Rate | Result | rx_overflow | edata_oor | Notes |
| --- | ---: | ---: | ---: | --- |
| 10 MS/s | pass | 0 | 0 | trigger OK, readback safe |
| 20 MS/s | pass | 0 | 0 | trigger OK, readback safe |
| 40 MS/s | pass | 0 | 0 | trigger OK, readback safe |

Output files were written under `capture/la_gray16_trigger_20260619/`, including
`hb_session_prepare_default_40msps_trigger.dsl`.

PRLE direct-internal-pair smoke:

- command: `la-parlio-rle-psram-bench --mode direct-internal-pair --sample-rate 10000000 --target-bytes 262144 --payload-bytes 193920 --psram-buffer-bytes 1048576`
- result: pass
- `done=1`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_edata_out_of_range_count=0`

Cross-mode no-reset validation after PRLE:

| Sequence | Result | rx_overflow | edata_oor | Notes |
| --- | ---: | ---: | ---: | --- |
| PRLE -> Gray16 40 MS/s | pass | 0 | 0 | no MCU reset |
| Gray16 40 MS/s -> 10 MS/s | pass | 0 | 0 | no MCU reset |

Normal 5 MHz old streaming regression check:

| Run | rx_overflow | comp_overflow | usb_overflow | comp_ring_high_watermark | Notes |
| --- | ---: | ---: | ---: | ---: | --- |
| 1 | 0 | 47 | 0 | 32/32 | old streaming path queue pressure |
| 2 | 0 | 69 | 0 | 32/32 | old streaming path queue pressure |

The 5 MHz normal streaming failure is tracked as a separate old-path issue. The
product high-rate path under active validation is direct raw-buffer/PRLE, and
the session preflight did not change compression policy, USB aggregation policy,
or the frame protocol.

## Conclusion

LA start paths now perform a consistent software cleanup before starting a new
session. Raw-buffer and PRLE validation can run across modes without requiring a
full P4 reset.

The next product task is to make the host-facing product commands consistently
use the cleaned start model, then continue productizing raw-buffer/PRLE mode
selection. The old normal streaming queue pressure remains a separate tracked
issue.
