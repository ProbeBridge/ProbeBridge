# LA PRLE USB variable-block streaming diagnostics, 2026-06-19

Base commit: `020accb la: diagnose prle usb stream host polling`

## Scope

This round investigated the 40 MHz x 16-channel PRLE path:

`PARLIO RX -> BitScrambler -> internal DMA blocks -> dual-core 2ch-pair PRLE encode -> PSRAM ring -> LA USB EP IN`

The goal was to reduce USB-side waste and determine whether the existing PSRAM-to-USB stream path can sustain real 40 MHz PRLE output. Normal LA streaming protocol, BitScrambler layout, RLE/RAW policy, and RAW pack kernels were not redesigned.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Firmware changes

- PRLE USB stream now sends `block_header_bytes + payload_bytes` parsed from each PSRAM block header instead of always sending the fixed logical block size.
- Invalid PRLE block headers are rejected and counted as header/xfer errors instead of being submitted to USB.
- PRLE USB submission is now driven by a dedicated `la_prle_usb` task. Encode/writer paths and USB completion callbacks only notify that task.
- Two EP IN streaming still supports EP85/EP86.
- Default PRLE block size for this experiment is `64B header + 16KB payload = 16448B`, giving 510 logical blocks in an 8MB PSRAM ring.
- The internal DMA bounce-buffer path was added behind `HBPROBE_LA_PRLE_USB_STREAM_BOUNCE`, but it is disabled by default because the measured result was worse.
- A writer-owned coalescing path exists as diagnostic code, but the production/default path remains encoder-owned DMA2D output. Writer coalescing was measured and rejected in this round.

## Host changes

- Added optional async PRLE stream reading with `python-libusb1` via `--prle-async-stream`.
- Host PRLE USB statistics now distinguish chunks, blocks, payload bytes, endpoint distribution, async completions, and sorted sequence errors.
- PRLE-to-Sigrok decode now sorts decoded frames by frame sequence before output. This lets the PC side tolerate frame-level reordering from dual EP IN reads while still detecting real sequence gaps.

## Test summary

All tests used 40 MHz sample rate, 16 active channels, `direct-internal-block`, external RX clock, and two LA EP IN endpoints unless noted.

| Case | Duration | Result | Key counters |
| --- | ---: | --- | --- |
| Encoder-owned DMA2D, 16KB PRLE blocks | 0.2 s | Pass as short burst | `raw_overflow=0`, `encode_overflow=0`, `psram_overflow=0`, `block_overflow=0`, `frames=495`, `usb_submit/complete=495/495` |
| Encoder-owned DMA2D, 16KB PRLE blocks | 1 s | Fails continuous streaming | `raw_overflow=0`, `encode_overflow=0`, but `psram_overflow=480`, `block_overflow=160`, `frames=2315` of about 2475 |
| Writer-owned 65KB block coalescing | 1 s | Rejected | `raw_overflow=9573`, `psram_overflow=10`, `block_overflow=5`; moving coalescing into writer/hot path reduced effective encode throughput |
| Internal DMA bounce buffer | 0.2 s | Rejected | `raw_overflow=748`, `psram_overflow=333`, `block_overflow=111`; extra copy/pressure made the pipeline worse |

## Representative passing short-burst run

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-reset --timeout-ms 10000
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge pos \
  --sample-rate 40000000 --active-channels 16 --seconds 0.2 \
  --payload-bytes 193920 --psram-buffer-bytes 8388608 \
  --stream-usb --stream-ep-count 2 \
  --stream-chunk-size 65024 --stream-timeout-ms 1000 \
  --stream-drain-seconds 3 --no-active-status-poll \
  --prle-async-stream --async-depth 4 \
  --timeout-ms 15000 --quiet
```

Result:

- `direct_completed_blocks=495`
- `direct_encoded_blocks=495`
- `frame_count=495`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `psram_block_overflow_count=0`
- `psram_block_bytes=16448`
- `psram_block_payload_bytes=16384`
- `usb_stream_submit_count=495`
- `usb_stream_complete_count=495`
- `usb_stream_claim_fail_count=0`
- `usb_stream_xfer_fail_count=0`
- `usb_stream_stale_complete_count=0`
- `hot_stage_acquire_avg/max=2/246 us`
- `hot_usb_submit_avg/max=13/530 us`
- Host saw `blocks=495`, `payload_bytes=4100580`, `duplicates=0`, `sorted_sequence_errors=0`.

The host-reported MB/s for this short test is not the active capture-window rate because it includes drain/close time and many small variable-length transfers.

## 1 second continuous result

The 1 second run is the important product finding:

- Front-end and encode path did not overflow: `raw_overflow=0`, `encode_overflow=0`.
- PSRAM logical block availability did overflow: `psram_overflow=480`, `psram_block_overflow_count=160`.
- All submitted USB transfers completed: `usb_stream_submit/complete=2315/2315`, `claim/xfer/stale=0/0/0`.
- Only 2315 frames were finalized instead of the expected about 2475.

This means the failure is no longer PARLIO capture or PRLE encode. It is the long-running interaction between PSRAM block lifetime, USB drain cadence, and continuous output rate.

## Rejected approaches

Writer-owned coalescing produced larger USB transfers, but it moved ordering/copy pressure back into the writer/hot path. The best writer-priority run still produced `raw_overflow=9573` and encoded only about 29.3MB raw before capture stopped. It is not a viable production path.

Internal DMA bounce buffers were also worse. They avoid direct PSRAM USB DMA exposure, but the extra copy and buffer pressure caused `raw_overflow=748` and `psram_overflow=333` in a 0.2 s run. The default remains direct PSRAM pointer submission.

## Product implication

The current code can support short bounded PRLE burst capture at 40 MHz x 16ch on the tested counter waveform. It cannot yet claim continuous 40 MHz x 16ch PRLE USB streaming.

For the product path, high-rate LA should be treated as:

1. Capture/encode into PSRAM while there is space.
2. If compressed or raw output exceeds USB drain rate, stop capture cleanly when the PSRAM block ring reaches a high-water/full condition.
3. Report overflow/full-stop status to PC.
4. Continue uploading the already captured PSRAM data to PC.

This matches the earlier product definition: USB streaming is useful when compression output fits the link; otherwise the device should preserve a bounded capture and make the limitation explicit.

## Next recommendation

Implement a product-grade PSRAM-full stop/upload path for PRLE:

- Add high-water and full-ring stop thresholds.
- Stop PARLIO safely before overwriting unsent blocks.
- Preserve block sequence headers for PC-side reorder and gap reporting.
- Let the USB stream task continue draining ready blocks after capture stops.
- PC should present the result as valid bounded capture plus “capture stopped because compressed output exceeded USB drain rate”.

Further continuous-stream optimization should avoid writer hot-path coalescing. If needed later, investigate encoder-owned block coalescing or a different PSRAM block format that keeps DMA2D ownership and large USB transfers without adding another hot-path copy.

## Verification

- `git diff --check -- code/hbprobe/main/hbprobe_la.c code/hbprobe/tools/hbprobe_bulk.py report/la_prle_usb_stream_variable_blocks_20260619.md`: pass
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`: pass
- Build environment: ESP-IDF 6.2
- Firmware size: `hbprobe.bin` `0x907d0`; app partition free `0x6f830` bytes, 44%
