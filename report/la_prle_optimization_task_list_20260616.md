# LA PRLE Optimization Task List

Date: 2026-06-16

Rule: each item must stop after completion and wait for human confirmation before the next item starts.

## Pending Tasks

1. Expand direct internal payload blocks
   - Current direct payload remains 192 KB, 6 x 32 KB blocks.
   - 224 KB and 256 KB static payloads failed with `ESP_ERR_NO_MEM` while two 32 KB PSRAM staging blocks are enabled.
   - Keep pending until internal RAM is cleaned up or the staging strategy is redesigned.

2. Investigate intermittent 5 MHz normal streaming `rx_overflow`
   - Known symptom: first normal streaming run can show small `rx_overflow`, clean retry usually passes.
   - This is outside the PRLE product path but must be understood before product stabilization.

## Completed Tasks

- Internal PRLE block builder: `55e2548 la: batch prle frames before psram flush`
- Async PRLE PSRAM writer: `a3196ed la: add async prle psram writer`
- Pair worker batching/queue first step: one remote core0 worker plus local encode-task pair range. See `report/la_prle_pair_worker_batching_20260616.md`.
- RLE hot path loop tightening: removed the per-word first-run branch and replaced indexed address calculation with a striding pointer in the 16ch pair-u64 encoder. See `report/la_prle_rle_hot_path_20260616.md`.
- Restored USB-friendly PRLE fixed block size: logical PSRAM blocks are 65024 bytes while internal staging remains two 32768-byte chunks. See `report/la_prle_fixed_block_stage_chunks_20260616.md`.
- Trimmed custom vendor OUT RX buffers: DAP 4KB, bridge 4KB each, LA 1KB. This recovered about 19KB static internal RAM. See `report/internal_ram_usage_rx_buffer_trim_20260616.md`.

## Findings

- Direct internal payload expansion feasibility: 224 KB and 256 KB static payloads are not safe with the current two-stage 32 KB PSRAM staging path; 192 KB remains the product limit for now. See `report/la_prle_direct_payload_expansion_20260616.md`.
