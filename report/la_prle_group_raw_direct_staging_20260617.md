# LA PRLE Group-Raw Direct Staging Report - 2026-06-17

## Base

- Base commit: `55471b9 la: add prle group raw fast path`
- Firmware build: pass
- Flash to ESP32-P4: pass

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`

## Implementation

This patch keeps the PRLE frame protocol unchanged and only changes the direct-internal-pair all-RAW path.

- Added `hbprobe_la_prle_pair_layout_info()` so direct all-RAW detection and normal pair RLE use the same group/sample/pair-mask calculation.
- Reused the entropy precheck result in `hbprobe_la_prle_encode_pair_word_rle_frame()` to avoid double precheck when the direct path has already inspected the block.
- Split PSRAM block append into:
  - prepare a complete frame slot in the current 65024-byte USB block
  - append one or more byte spans into the open block
  - finish one logical frame
- Added direct group-raw append:
  - write the 48-byte PRLE frame header from stack
  - append the original 16ch/4s group-major raw payload directly
  - do not build an intermediate `s_prle_frame` for all-RAW group-major frames

The mixed pair RLE path, host protocol, BitScrambler program, USB block size, and 65024-byte EP-IN block format were not changed.

## Results

### 40MHz full target, 1MiB

Command output:

- Log: `capture/prle_group_raw_direct_staging_20260617/mixed_40m_external.log`

| Metric | Previous group-raw fast path | Direct staging |
|---|---:|---:|
| raw_overflow | 229 | 229 |
| encode_overflow | 0 | 0 |
| psram_overflow | 0 | 2 |
| frames | 10 | 9 |
| raw_frames | 10 | 9 |
| last_raw_mask | 0x00ff | 0x00ff |
| pair encode avg/max | 471 / 1056 us | 173 / 338 us |
| append avg/max | 868 / 2808 us | 1207 / 3373 us |
| total avg/max | 1726 / 4267 us | 1785 / 4186 us |
| stage acquire fail | 0 | 1 |

Direct staging successfully removes the all-RAW frame scratch build cost, but it does not make 40MHz realtime. The bottleneck moved clearly to PSRAM block staging/acquire/finalize.

### 40MHz short target with SR decode

Command output:

- Log: `capture/prle_group_raw_direct_staging_20260617/mixed_40m_external_group_raw_decode.log`
- SR output: `capture/prle_group_raw_direct_staging_20260617/mixed_40m_external_group_raw.sr`

Result:

- Decode passed: `blocks=3`, `frames=6`, `samples=96960`, `sample_rate=40000000`
- `raw_overflow=10`
- `encode_overflow=0`
- `psram_overflow=0`
- `pair encode avg/max=144/527us`
- `append avg/max=804/2266us`
- `total avg/max=1173/3275us`

This confirms the direct group-raw frame format remains host-decodable.

### 10MHz mixed PRLE regression

Command output:

- Log: `capture/prle_group_raw_direct_staging_20260617/mixed_10m_external.log`

Result:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `raw_queue_high_watermark=2/6`
- `frames=32`
- `rle_frames=32`, `raw_frames=32`
- `last_rle_mask=0x0073`, `last_raw_mask=0x008c`
- `pair encode avg/max=567/1973us`
- `append avg/max=226/1102us`
- `total avg/max=1130/2367us`

The mixed pair-RLE path still passes at 10MHz.

### Normal 5MHz LA Streaming

Normal `la-capture --sample-rate 5000000` still fails at start with EP0 pipe error / status `last_error=0x101`. This is the existing normal LA start issue and this patch did not touch that path.

## Conclusion

Direct group-raw staging is functionally correct and reduces the all-RAW pair/entropy stage substantially. It does not solve 40MHz realtime because the remaining cost is dominated by:

- raw payload copy into staging
- staging slot acquisition
- block finalization
- PSRAM writer cadence
- raw buffer cache msync

The next optimization should target the fixed-block staging pipeline, not RLE arithmetic. The likely next patch is to bypass staging for group-raw payloads by writing the frame header plus raw payload directly into the final PSRAM USB block, or to increase/decouple staging slots enough that writer latency no longer blocks the encoder.
