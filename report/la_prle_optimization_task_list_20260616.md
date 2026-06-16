# LA PRLE Optimization Task List

Date: 2026-06-16

Rule: each item must stop after completion and wait for human confirmation before the next item starts.

## Pending Tasks

1. Expand direct internal payload blocks
   - Current direct payload remains 192 KB, 6 x 32 KB blocks.
   - 224 KB and 256 KB static payloads failed with `ESP_ERR_NO_MEM` while two 32 KB PSRAM staging blocks are enabled.
   - Keep pending until internal RAM is cleaned up or the staging strategy is redesigned.

2. Restore or optimize PRLE fixed block size
   - Current async writer uses 32768-byte fixed blocks because two 65024-byte staging blocks do not fit current internal heap.
   - Target: recover USB-friendly 65024-byte blocks after static LA memory reservation or internal RAM cleanup.

3. Investigate intermittent 5 MHz normal streaming `rx_overflow`
   - Known symptom: first normal streaming run can show small `rx_overflow`, clean retry usually passes.
   - This is outside the PRLE product path but must be understood before product stabilization.

## Completed Tasks

- Internal PRLE block builder: `55e2548 la: batch prle frames before psram flush`
- Async PRLE PSRAM writer: `a3196ed la: add async prle psram writer`
- Pair worker batching/queue first step: one remote core0 worker plus local encode-task pair range. See `report/la_prle_pair_worker_batching_20260616.md`.
- RLE hot path loop tightening: removed the per-word first-run branch and replaced indexed address calculation with a striding pointer in the 16ch pair-u64 encoder. See `report/la_prle_rle_hot_path_20260616.md`.

## Findings

- Direct internal payload expansion feasibility: 224 KB and 256 KB static payloads are not safe with the current two-stage 32 KB PSRAM staging path; 192 KB remains the product limit for now. See `report/la_prle_direct_payload_expansion_20260616.md`.
