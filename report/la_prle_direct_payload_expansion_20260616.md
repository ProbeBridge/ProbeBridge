# LA PRLE Direct Payload Expansion

Date: 2026-06-16

Base commit: `faa57b9 la: encode prle pair range locally`

## Scope

This is task 2 from `report/la_prle_optimization_task_list_20260616.md`.

Rule followed: stop after this task and wait for human confirmation before starting the next task.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `report/la_prle_optimization_task_list_20260616.md`
- `report/la_prle_direct_payload_expansion_20260616.md`

## Goal

Try to increase the direct-internal PRLE payload ring beyond the current:

- 192 KB static internal payload
- 6 x 32 KB direct DMA blocks

The target was to add more DMA ring slack for 40 MHz x 16ch PRLE capture.

## Attempts

### 256 KB Static Payload

Change tested:

- `HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES = 256 KB`
- `HBPROBE_LA_PRLE_ZC_MAX_PAYLOAD_BYTES = 256 KB`
- host `--payload-bytes` validation raised to 256 KB

Build result: passed.

Size result:

- DIRAM used: 547136 bytes
- DIRAM remaining: 29328 bytes

Runtime result:

- PRLE start failed at control transfer with USB pipe error.
- Firmware status showed `last_error=0x101` (`ESP_ERR_NO_MEM`).
- Idle internal heap before failed start was about `84752` bytes, largest block `36864` bytes.

Conclusion: 256 KB is not safe in the current RAM layout.

### 224 KB Static Payload

Change tested:

- `HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES = 224 KB`
- `HBPROBE_LA_PRLE_ZC_MAX_PAYLOAD_BYTES = 224 KB`
- host validation raised to 224 KB

Build result: passed.

Size result:

- DIRAM used: 514368 bytes
- DIRAM remaining: 62096 bytes

Runtime result:

- PRLE start still failed with `last_error=0x101` (`ESP_ERR_NO_MEM`).
- Failure happened before fixed PSRAM block fields were configured.
- Status at failure:
  - `direct_payload_bytes=229376`
  - `direct_block_count=7`
  - `internal_free_bytes=117452`
  - `internal_largest_free_block=45056`
  - `psram_block_bytes=0`

Interpretation: the two 32 KB internal DMA PSRAM staging buffers cannot be allocated reliably after increasing the static direct payload to 224 KB.

## Code Kept

The payload size increase was reverted. Product limit remains:

- `HBPROBE_LA_PRLE_ZC_DEFAULT_PAYLOAD_BYTES = 192 KB`
- `HBPROBE_LA_PRLE_ZC_MAX_PAYLOAD_BYTES = 192 KB`
- 6 x 32 KB direct DMA blocks

One allocation-order improvement was kept:

- configure fixed PSRAM staging buffers before creating PRLE worker tasks

Reason: large DMA-capable buffers should be allocated before task stacks fragment internal heap. This did not make 224 KB viable, but it is the safer allocation order for the existing 192 KB path.

## Regression Results

### Current 192 KB Build Size

- DIRAM used: 481600 bytes
- DIRAM remaining: 94864 bytes

### 40 MHz, 16ch, direct-internal-pair, 8 MB target

Command used:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --target-bytes 8388608 \
  --payload-bytes 196608 \
  --psram-buffer-bytes 4194304 \
  --quiet \
  --timeout-ms 10000
```

Result:

| Field | Value |
|---|---:|
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| direct_completed/encoded_blocks | 256/256 |
| raw_queue_high_watermark | 3/6 |
| dma2d_write_count | 2 |
| dma2d_write_avg/max_us | 485/800 |
| encode_avg/max_us | 257/740 |
| total_avg/max_us | 260/743 |
| psram_block_header_write/error | 2/0 |
| psram_block_frame_split_count | 1 |

Result: passed.

### 5 MHz Normal Streaming Regression

First run:

- `rx_overflow=3`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=8/8`

Clean retry:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=6/32`
- PC observed throughput: `11.17 MB/s`

This remains the separate normal-streaming intermittent overflow task.

## Conclusion

Direct internal payload expansion is not currently viable without changing other internal RAM users.

The practical product limit remains 192 KB / 6 x 32 KB blocks while keeping:

- two 32 KB internal DMA PSRAM staging buffers
- PRLE encode task
- PRLE stop task
- PRLE PSRAM writer task
- PRLE pair worker
- existing USB/DAP/bridge static buffers

The next route to larger direct payload depth is not a simple constant change. It requires one of:

- static LA memory budgeting that reserves all LA internal DMA buffers together
- reducing or moving existing static DAP/bridge/USB buffers
- redesigning PSRAM staging so it does not need two full 32 KB internal DMA blocks
- splitting product modes so high-rate PRLE reserves more internal RAM when DAP/bridge are idle

## Next Task

Wait for human confirmation before starting:

1. RLE hot path deeper optimization.
