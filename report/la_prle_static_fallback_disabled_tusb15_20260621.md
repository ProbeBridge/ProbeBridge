# LA PRLE Static Fallback Disabled and USB Priority Retest

Date: 2026-06-21

## Goal

Close the static PSRAM fallback payload path and retest the 40 MHz PRLE product path. Also raise the TinyUSB task priority so USB completion/reclaim has a better chance to run while LA encoder tasks are busy.

## Changes

- `code/hbprobe/main/hbprobe_la.c`
  - Removed `s_prle_static_direct_payload` from `EXT_RAM_BSS`.
  - Disabled the non-block-worker direct PRLE static fallback path with `ESP_ERR_NOT_SUPPORTED`.
  - Kept product `direct-internal-block` on heap allocated internal DMA memory.
  - Set direct PRLE payload default to 5 blocks: `5 * 32256 = 161280` bytes.
  - 6+ blocks were tested and failed to start reliably, despite idle `internal_largest_free_block` looking large enough. Runtime start still needs PARLIO/BitScrambler/DMA2D/task allocations, so 5 blocks remains the stable product baseline.

- `code/hbprobe/main/main.c`
  - Raised TinyUSB task from priority 10 to 15 on CPU1:
    `TINYUSB_TASK_CUSTOM(6144, 15, 1)`.

- `code/hbprobe/tools/hbprobe_bulk.py`
  - Updated CLI PRLE direct payload default to 5 blocks.
  - Skipped the product capture preflight entropy probe. The product path already always uses PRLE block-worker; the probe created an extra capture/reset cycle and triggered USB control timeout after a successful 8ch probe.

## Build

Firmware build passed with `hbprobe_p4_macos.py build`.

Firmware was flashed to the main P4 board through USB Serial/JTAG.

## Key Diagnostics

Direct payload allocation sweep:

| Payload blocks | Payload bytes | Result |
| --- | ---: | --- |
| 5 | 161280 | Starts and captures |
| 6 | 193536 | START stalls/fails |
| 7 | 225792 | START stalls/fails |
| 8 | 258048 | START stalls/fails |

Conclusion: increasing the direct raw queue beyond 5 blocks is not currently safe with available internal DMA heap and runtime allocations.

## 40 MHz Product PRLE Retest

Command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-product-capture \
  --sample-rate 40000000 \
  --seconds 2 \
  --product-storage-bytes 31457280 \
  --no-product-artifacts \
  --prle-async-stream \
  --stream-chunk-size 65536 \
  --async-depth 8 \
  --stream-drain-seconds 4 \
  --no-active-status-poll \
  --quiet
```

| Channels | Result | raw_overflow | encode_overflow | psram_overflow | direct blocks | raw q HWM | written B/s | USB completed |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 8 | streaming_live | 0 | 0 | 0 | 5 | 4/5 | 23095648 | 46415734 |
| 9 requested / 10 logical | capture_overflow | 18 | 0 | 0 | 5 | 5/5 | 23926400 | 48131529 |
| 10 | streaming_live | 0 | 0 | 0 | 5 | 5/5 | 23886367 | 48050941 |

The 9-channel run hit a small raw queue overflow while the 10-channel run was clean. This points to a borderline scheduling/jitter issue in the 5-block raw queue rather than USB bandwidth.

## Current Conclusion

- Static PSRAM fallback is closed.
- Product direct PRLE capture still uses internal DMA memory only.
- Raising TinyUSB priority did not hurt the clean 8ch/10ch product path.
- 5 direct blocks is the current stable internal RAM ceiling.
- 40 MHz PRLE at 10 logical channels can pass a 2 second product-path run, but 9/10ch is still close enough to the limit that more repeated testing is needed before calling it product-stable.

## Next Step

Do not increase internal direct blocks further until internal RAM is freed. The next useful optimization is reducing raw queue jitter/worker long-tail time, not adding PSRAM fallback or changing the verified bitscrambler/encoder format.
