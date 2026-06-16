# LA Entropy Auto Product Path - 2026-06-17

## Base

- Base commit: `76a26b0 la: fix bitscrambler channel order`
- Goal: stabilize the product-path LA entropy decision flow:
  - low-entropy capture uses 2-channel-pair u64 PRLE into PSRAM blocks and USB drain;
  - high-entropy capture uses direct PSRAM raw-buffer mode;
  - raw-buffer capture stops before payload overwrite and reports the condition to the host;
  - normal 5MHz streaming remains usable.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## Firmware Changes

### PRLE Internal Staging

PRLE PSRAM staging was changed from dynamic internal-DMA allocation to static internal-DMA staging buffers:

```text
HBPROBE_LA_PRLE_PSRAM_STAGING_BLOCK_COUNT = 2
stage size = 32768 bytes
total static staging = 64 KiB
```

This fixed the previous `ESP_ERR_NO_MEM` start failure in `direct-internal-pair` when the firmware had enough total internal free RAM but not enough contiguous internal DMA heap for four dynamic 32 KiB staging blocks.

The release path now avoids freeing these static staging buffers.

### Start Failure Cleanup

`hbprobe_la_start()` now uses a shared cleanup path on start failure:

- stop BitScrambler;
- destroy PARLIO;
- release USB aggregate buffers;
- release normal LA capture buffers;
- release retained raw-memory buffers on LA reset.

This prevents a failed LA start from leaving internal buffers allocated and reducing the next start's contiguous internal DMA heap.

### Normal LA Task Priorities

Normal LA task priorities were raised and named:

```text
encode task: priority 12
cache sync task: priority 10
USB task: priority 9
```

This improved normal 5MHz streaming stability after high-rate benchmark runs.

### USB Aggregate Preallocation

LA start-time USB aggregate preallocation was reduced from two buffers to one buffer:

```text
HBPROBE_LA_USB_START_PREALLOC_COUNT = 1
```

The remaining aggregate buffers are still internal DMA capable and allocated by the existing USB path when needed. This reduces start-time internal contiguous allocation pressure.

## Host Changes

### High-Entropy Raw-Buffer Clamp

`la-capture-auto` now clamps high-entropy direct raw-buffer target bytes to avoid overwriting the PSRAM payload before stop completes:

```text
safe_target_bytes = align64(payload_bytes - max(64, rx_bytes))
```

If the requested target exceeds the safe target, the host prints:

```text
psram_full_overflow=1
requested_target_bytes=<original request>
target_bytes=<safe target>
payload_bytes=<payload>
stop_guard_bytes=<guard>
```

This models the product behavior: when high-entropy raw data would exceed bounded PSRAM capture depth, sampling stops before overwrite and the host is told that the requested capture did not fit.

### Raw-Buffer Validity Text

`la-capture-raw-buffer` no longer treats every descriptor address wrap as payload overwrite. A descriptor address wrap can happen because the first partial callback begins near the end of the descriptor ring, while the captured segment table still preserves chronological order.

The host now reports a bounded capture as valid when:

```text
target_bytes <= payload_size
observed_bytes <= payload_size
```

If descriptor wrap occurred without overwrite, the printed validity is:

```text
valid bounded burst (descriptor address wrapped, segment order preserved)
```

## macOS P4 Workflow Skill

The macOS workflow helper now has a `build` command and `flash-current` waits for the ROM serial port after build before running esptool. This avoids selecting a stale `/dev/cu.usbmodem*` path before the build delay.

Commands:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

## Test Results

Build and flash:

| Test | Result |
| --- | --- |
| `hbprobe_p4_macos.py build` | PASS |
| `hbprobe_p4_macos.py flash-current` | PASS |
| App returned after clearing force-download bit | PASS |

Build size:

```text
hbprobe.bin size: 0x842a0
app partition free: 0x7bd60
```

### A. Low-Entropy PWM Auto Path

Setup:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-pattern-clock-start --base-hz 20000000
code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.03 \
  --target-bytes 524288 \
  --entropy-probe-bytes 262144 \
  --psram-buffer-bytes 1048576 \
  --stream-drain-seconds 0.5 \
  --quiet
```

Result:

| Field | Value |
| --- | ---: |
| entropy decision | `rle-useful` |
| high_entropy | 0 |
| probe frames | 8 |
| probe rle_frames | 8 |
| probe raw_frames | 0 |
| probe ratio_x1000 | 137608 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| stream submit/complete | 2 / 2 |
| host bad headers | 0 |
| host sequence errors | 0 |

The full PRLE run completed with no raw, encode, PSRAM, or USB stream overflow. The resulting PRLE stream contained mixed channel decisions where the noisy channel was stored raw and the stable channels were RLE-compressed:

```text
rle_frame_count = 16
raw_frame_count = 16
last_rle_mask = 0x007f
last_raw_mask = 0x0080
```

### B. High-Entropy Counter Auto Path

Setup:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start --hw-kind counter12 --base-hz 20000000
code/hbprobe/tools/hbprobe_bulk.py la-capture-auto \
  --sample-rate 40000000 \
  --seconds 0.02 \
  --target-bytes 1048576 \
  --payload-bytes 524288 \
  --rx-bytes 4096 \
  --entropy-probe-bytes 262144 \
  --entropy-threshold-x1000 999999999 \
  --quiet
```

Result:

| Field | Value |
| --- | ---: |
| entropy decision | `mixed-raw-frame` |
| high_entropy | 1 |
| requested_target_bytes | 1048576 |
| clamped target_bytes | 520192 |
| payload_bytes | 524288 |
| stop_guard_bytes | 4096 |
| psram_full_overflow | 1 |
| capture_done | 1 |
| rx_overflow | 0 |
| edata_out_of_range | 0 |
| raw_mem_buffer_overflow | 0 |
| descriptor_wrap_count | 1 |
| observed bytes | 520508 |
| validity | valid bounded burst, descriptor address wrapped |

This confirms that high-entropy data uses direct PSRAM raw-buffer mode rather than normal streaming encode. The host reports that the original 1 MiB request exceeded the 512 KiB payload depth and stopped at the safe target before overwrite.

### C. Normal 5MHz Streaming Regression

With the HP counter pattern still running, one diagnostic run showed transient downstream pressure:

```text
rx_overflow = 0
comp_overflow = 16
usb_overflow = 0
comp_ring_high_watermark = 32
```

After stopping the HP pattern source, the same 5MHz normal streaming command passed cleanly:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-stop
code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 0.5 --quiet
```

| Field | Value |
| --- | ---: |
| rx_overflow | 0 |
| comp_overflow | 0 |
| usb_overflow | 0 |
| raw_ring_high_watermark | 3 / 8 |
| comp_ring_high_watermark | 32 / 32 |
| raw_direct_pack_avg_us | 67 |
| raw_direct_pack_max_us | 196 |
| PC throughput | 11.28 MB/s |
| aggregate compression ratio | 0.90x |

This keeps the existing 5MHz normal streaming path usable, but the full comp queue high watermark shows there is still little downstream margin.

## Conclusions

- Low-entropy product path: PRLE direct-internal-pair capture to PSRAM and 2x EP IN drain is working.
- High-entropy product path: direct PSRAM raw-buffer capture is selected and bounded correctly.
- Payload overflow behavior: the host now clamps target bytes and reports `psram_full_overflow=1` instead of letting the raw buffer become a circular overwritten view.
- Descriptor address wrap is not treated as data overwrite unless observed bytes exceed payload depth.
- Normal 5MHz streaming is clean when the HP synthetic pattern source is stopped.

## Remaining Work

- Task 3: run 12-bit counter sample-continuity validation and verify there are no capture gaps.
- Task 0: continue root-causing the 44us window gaps seen with `rx-bytes=32768`; current safe validation should continue using `rx-bytes=4096`.
- Later: move synthetic protocol generation away from HP resources or treat HP pattern-source runs as full-system stress tests rather than normal streaming regression.
- Later: implement full raw-buffer readback/decode continuity validation for larger direct-PSRAM captures.
