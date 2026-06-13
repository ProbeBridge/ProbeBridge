# HBProbe LA USB FIFO Restore and Stream Validation - 2026-06-13

## Summary

Restored the previously solved ESP32-P4 DWC2 FIFO allocation workaround for the full
CDC + CMSIS-DAP + bridge + LA USB descriptor.

The LA interface now opens with the original endpoint layout:

- DAP: `0x01` OUT, `0x81` IN
- Bridge: `0x02` OUT, `0x82` IN, `0x07` OUT, `0x87` IN
- LA: `0x03` OUT, `0x85` IN, `0x86` IN

The root cause was not the P4 endpoint-count limit. The failed build had lost the
HBProbe DWC2 FIFO tuning hook, so TinyUSB tried to allocate full 512-byte TX FIFO
space for every IN endpoint. It then failed while opening LA endpoint `0x86`.

## FIFO Fix

Restored the ESP32-P4-specific TX FIFO sizing policy in TinyUSB DWC2:

- Keep HS bulk data endpoints at one 512-byte packet FIFO.
- Shrink only CDC data IN endpoint `0x84` to 16 words.
- Keep LA `0x85` and `0x86` descriptors at 512-byte MPS.

This matches the previous benchmark-era solution and avoids deleting an LA IN
endpoint just to work around FIFO RAM allocation.

## Added Diagnostics

Added `HBPROBE_REQ_USB_DEBUG_STATUS` / `usb-debug-status` to inspect USB class
open state over EP0:

- mounted / ready / speed
- vendor interface open mask
- open/reset call counters
- last opened interface and endpoint count
- last failed endpoint
- opened IN/OUT endpoint masks

Also extended LA status with PSRAM/internal heap free/largest-block fields.

## Validation

Build:

```bash
source /Users/franklong/esp/esp-idf/export.sh >/tmp/hbprobe_idf_export.log && idf.py build
```

Result:

- build passed
- `hbprobe.bin` size: `0xaeed0`
- app partition free: `0x51130` bytes

After flashing, USB debug status:

```text
mounted=1
ready=1
speed=2
vendor_open_mask=7
open_failures=0
last_open_itf=4
last_open_num_eps=3
last_open_return_len=30
last_open_failed_ep=0
opened_out_ep_mask=0x0000008e
opened_in_ep_mask=0x000000e6
```

`opened_in_ep_mask=0xe6` confirms `0x81`, `0x82`, `0x84`, `0x85`, `0x86`, and
`0x87` opened.

LA status after enumeration:

```text
usb_open=1
last_error=0
psram_free_bytes=33462664
psram_largest_free_block=33030144
```

## Stream Test Results

1 MHz pattern capture:

```bash
python code/hbprobe/tools/hbprobe_bulk.py la-capture-pattern \
  --seconds 1 --sample-rate-hz 1000000 \
  --pattern-mode alt-5a --pattern-frequency-hz 10000 \
  -s 4096 --timeout-ms 2000 --quiet
```

Result:

```text
raw_bytes=1243128
compressed_bytes=165862
usb_bytes=164230
frames=606
rx_overflow=0
comp_overflow=382
usb_overflow=0
compression=7.48x
wire throughput=0.16 MB/s
```

10 MHz pattern capture:

```text
raw_bytes=2592760
compressed_bytes=344360
usb_bytes=272
frames=1266
rx_overflow=20685
comp_overflow=1258
usb_overflow=0
host read timed out
```

The device stayed enumerated after the 10 MHz timeout:

```text
mounted=1
ready=1
vendor_open_mask=7
usb_open=1
```

## Current Interpretation

The recovered FIFO workaround fixes enumeration and endpoint opening. The remaining
LA stream loss is a data-pipeline issue:

- raw block is only 4096 bytes, i.e. 2048 bytes of 16-channel samples per frame
- compressed output for the low-entropy test pattern is about 272 bytes per frame
- each frame is submitted as a separate USB transfer on `0x85`
- at 1 MHz the system produces roughly 976 raw blocks/s, while the current USB
  submit/read path drains about 600 frames/s
- at 10 MHz the raw block rate is about 4880 blocks/s, far beyond the current
  per-frame transfer path

The USB bus bandwidth is not the limiting factor in these tests. The transfer
granularity and firmware pipeline scheduling are the limiting factors.

## Next Work

Recommended next changes:

1. Aggregate multiple encoded frames into one PSRAM USB block before submitting to
   `0x85`.
2. Increase PARLIO raw block size if internal RAM budget allows, or add larger raw
   DMA buffers in PSRAM only if DMA/cache constraints are proven safe.
3. Add an explicit frame sequence-gap counter in the host tool.
4. Re-test 1 MHz and 10 MHz after aggregation, then decide whether dual LA IN
   endpoint scheduling is useful.
