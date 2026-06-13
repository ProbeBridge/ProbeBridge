# HBProbe LA USB DMA Buffer, Ownership, and Profiling Fix - 2026-06-13

## Summary

This patch fixes the unsafe LA USB stream payload buffer path without changing the
known-good PARLIO continuous RX mode.

PARLIO remains unchanged:

- `on_partial_receive` is still used.
- `partial_rx_en = true`.
- `indirect_mount = true`.
- No `on_receive_done` path was introduced.
- No `parlio_rx_unit_receive_from_isr()` rearm path was introduced.

## USB TX Path Audit

The LA stream sends data to the host through:

```text
PARLIO partial RX
  -> raw internal ring
  -> encode task
  -> compressed PSRAM blocks
  -> USB aggregate buffer
  -> usbd_edpt_xfer(0, HBPROBE_LA_EP_IN0, usb->data, usb->len)
```

Only the final USB aggregate buffer is passed directly to TinyUSB/DWC2 DMA.
Compressed blocks may remain in PSRAM because they are copied into the aggregate
buffer before USB submission.

## Allocation Fix

The LA USB aggregate buffer now uses internal DMA-capable memory only:

```c
#define HBPROBE_LA_USB_DMA_CAPS \
    (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
```

Allocation uses `heap_caps_aligned_calloc()` with 64-byte alignment. Runtime
checks verify:

- `esp_ptr_internal()`
- `esp_ptr_dma_capable()`

There is no PSRAM fallback for the USB aggregate buffers.

The aggregate block size was set to `8192` bytes and count to `2`. This avoids
the previous internal-RAM exhaustion seen with `2 x 32768` while still fitting a
high-entropy frame from a 4 KB raw block and aggregating multiple low-entropy RLE
frames.

## Ownership Hardening

Added explicit USB aggregate block ownership:

- per-block state and generation
- `s_usb_blocks_in_use`
- `s_usb_inflight_generation`
- stale completion counter
- double-free detection counter
- submit/complete counters

Start/reset waits for all USB aggregate blocks to be idle before reusing queues.
Stop does not free an in-flight USB buffer. The host capture tool now drains LA
IN briefly after `LA_STOP`, allowing the final submitted IN transfer to complete
and return the DMA buffer normally.

## Profiling Added

LA status now reports:

- partial callback count and callbacks/sec
- partial min/avg/max bytes
- raw bytes/sec
- ISR memcpy bytes/sec
- raw ring high watermark
- comp ring high watermark
- encode max/avg us per raw block
- RLE useful count
- RLE raw fallback count
- USB submit/complete/stale/double-free counters
- USB aggregate min/avg/max frames
- USB aggregate min/avg/max bytes

## Build

Commands:

```bash
/Users/franklong/.espressif/python_env/idf6.2_py3.14_env/bin/python \
  -m py_compile code/hbprobe/tools/hbprobe_bulk.py

source /Users/franklong/esp/esp-idf/export.sh >/tmp/hbprobe_idf_export.log && idf.py build
```

Result:

- Python syntax check passed.
- Firmware build passed.
- `hbprobe.bin` size: `0xafa40`
- app partition free: `0x505c0`

## Hardware Test

Board was flashed through ROM port `/dev/cu.usbmodem11301`.
`/dev/cu.usbmodem11401` was present as ESP32-P4 USB Serial/JTAG, but serial logs
were not needed for this pass.

Post-flash USB status:

```text
mounted=1
ready=1
speed=2
vendor_open_mask=7
open_failures=0
opened_out_ep_mask=0x8e
opened_in_ep_mask=0xe6
```

Clean idle LA status:

```text
raw_block_size=4096
comp_block_count=32
usb_open=1
last_error=0
internal_free_bytes=165732
internal_largest_free_block=98304
```

1 MHz LA capture command:

```bash
python code/hbprobe/tools/hbprobe_bulk.py la-capture-pattern \
  --seconds 1 --sample-rate-hz 1000000 \
  --pattern-mode alt-5a --pattern-frequency-hz 10000 \
  -s 32768 --timeout-ms 2000 --quiet
```

Result:

```text
raw_bytes=1310712
compressed_bytes=174562
usb_bytes=170210
frames=640
rx_overflow=240
comp_overflow=140
usb_overflow=0
usb_submit_count=78
usb_complete_count=78
usb_stale_complete_count=0
usb_double_free_detected=0
usb_inflight_high_watermark=1
partial_callback_count=1020
partial_callbacks_per_sec=925
partial_min/avg/max_bytes=2041/2047/2048
raw_ring_high_watermark=8
comp_ring_high_watermark=32
encode_max_us=1934
encode_avg_us=1600
usb_aggregate_frames min/avg/max=8/8/8
usb_aggregate_bytes min/avg/max=2176/2182/2224
```

Host-side post-stop drain:

```text
drained after stop: 2176 bytes in 1 reads
```

After drain, `usb_inflight=0`.

## Interpretation

The USB DMA safety issue is fixed, and USB ownership is behaving correctly in the
1 MHz test:

- no USB overflow
- no stale completion
- no double-free
- submit count equals complete count after host drain

The remaining loss is not USB bandwidth. Profiling shows both rings saturate:

- raw ring high watermark: `8/8`
- comp ring high watermark: `32/32`
- encode average: about `1.6 ms` per raw block
- partial callback rate: about `925/s`

The encode task cannot keep up with the no-gap PARLIO partial stream. This causes
`comp_overflow`, then back-pressure into the raw ring, then `rx_overflow`.

## Next Patch

Do not change PARLIO continuous RX mode yet. The next useful patch should reduce
CPU cost after the partial callback:

1. Optimize the encoder to avoid double scanning when RLE falls back to raw pack.
2. Add a cheaper fast path for low-entropy channels or precomputed bit extraction.
3. Evaluate raw block zero-copy / DMA block reference rotation as a separate
   design, preserving no-gap infinite partial RX.
4. Consider moving RLE to FPGA/front-end for HBPN+ if 1 MHz 16-channel continuous
   capture must be lossless on P4-only hardware.
