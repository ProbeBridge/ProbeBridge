# LA raw memory capture 40MHz feasibility

Date: 2026-06-14
Base commit: 45f7ae9 (`la: add isolated parlio rx benchmark modes`)

## Scope

This patch adds raw-memory-only LA benchmark modes. It does not change the normal LA streaming protocol, RLE/RAW/AUTO compression policy, RAW pack kernels, USB aggregation policy, or the production PARLIO no-gap receive mode.

Production PARLIO mode remains:

- `on_partial_receive = hbprobe_la_parlio_partial_cb`
- `partial_rx_en = true`
- `indirect_mount = true`

## Files changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Modes implemented

### RAW_MEM_COUNT_ONLY

Starts PARLIO + BitScrambler with the same no-gap partial receive mode and only counts partial callbacks and bytes. It does not copy into the raw ring, does not encode, and does not send LA data over USB.

### RAW_MEM_COPY_TO_PSRAM

Starts PARLIO + BitScrambler with the same no-gap partial receive mode and copies `edata->data` into a preallocated PSRAM buffer. It does not run RLE, RAW pack, encode, comp queue, or USB streaming. A 32-bit FNV-1a checksum is computed after stop, not in ISR.

The PSRAM buffer is allocated with:

- alignment: 64 bytes
- caps: `MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT`

This is not true DMA-to-PSRAM. Current mode keeps `indirect_mount=true`, so the driver/SoC receive path writes into the PARLIO receive buffer and the benchmark performs a software copy to PSRAM in the partial callback.

## PSRAM allocation finding

Fresh boot status:

- `psram_free_bytes = 33462664`
- `psram_largest_free_block = 33030144`

So the board can provide a near-32MB contiguous PSRAM allocation.

The earlier 16MB/24MB largest-block issue was caused by the first raw-memory benchmark implementation calling the full normal LA `hbprobe_la_alloc_buffers()` path. That path allocates the normal streaming comp block pool:

- `HBPROBE_LA_COMP_BLOCK_COUNT = 32`
- `HBPROBE_LA_COMP_BLOCK_SIZE = 65536`
- total comp PSRAM pool: 2,097,152 bytes

Those blocks are not used by raw-memory benchmarks and fragmented the largest free block after the raw benchmark buffer was released. The patch now makes raw-memory benchmark modes allocate only the minimal PARLIO/debug internal buffers. After a 24MB raw-memory allocation/stop test, status returned to:

- `psram_free_bytes = 33462664`
- `psram_largest_free_block = 33030144`

## Host command

Added:

```bash
hbprobe_bulk.py la-bench-raw-mem --mode count --sample-rate 40000000 --seconds 0.05
hbprobe_bulk.py la-bench-raw-mem --mode copy-psram --sample-rate 40000000 --seconds 0.05 --buffer-bytes 4194304
```

Supported modes:

- `count`
- `copy-psram`

`direct-psram-dma` is intentionally rejected by the host tool. Implementing that would require changing receive ownership/semantics and was outside this patch.

## Build

Command:

```bash
idf.py build
```

Result: pass.

Firmware size:

- `hbprobe.bin` size: `0xb1a30`
- app partition free: `0x4e5d0` bytes, 31%

Additional checks:

- `git diff --check`: pass
- `python -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass

## Test results

### Count-only

| Mode | Rate | Duration | Captured bytes/sec | rx_overflow | Buffer overflow | Result |
|---|---:|---:|---:|---:|---:|---|
| count | 5MHz | 1s | 9,994,726 | 0 | 0 | pass |
| count | 10MHz | 1s | 19,988,770 | 0 | 0 | pass |
| count | 20MHz | 1s | 39,976,051 | 0 | 0 | pass |
| count | 40MHz | 1s | 79,913,290 | 0 | 0 | pass |

Conclusion: PARLIO + BitScrambler + partial callback counting can sustain 40MHz x 16ch raw output, about 80MB/s, for a 1-second run.

### Copy-to-PSRAM

| Mode | Rate | Requested duration | Buffer | Captured bytes/sec | rx_overflow | Buffer overflow | Callback avg/max | Result |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| copy-psram | 5MHz | 1s | 12MB | 9,987,717 | 0 | 0 | 23/148us | pass |
| copy-psram | 10MHz | 0.5s | 12MB | 19,873,640 | 0 | 0 | 23/31us | pass |
| copy-psram | 20MHz | 0.2s | 12MB | 39,354,807 | 0 | 0 | 23/30us | pass |
| copy-psram | 40MHz | 0.01s | 16/24MB | start control timeout/reset | n/a | n/a | n/a | fail |

The 40MHz copy-to-PSRAM test fails before a clean stop/status result. The start control transfer times out and the device returns to fresh idle state afterward. This is consistent with the 20MHz copy measurement: copying one 2048-byte partial block to PSRAM costs about 23us, while a 40MHz 16ch stream produces a 2048-byte partial block about every 25.6us. That leaves too little headroom for USB control, stop handling, or other firmware work.

## Normal 5MHz streaming regression

Command:

```bash
hbprobe_bulk.py la-capture-pattern --sample-rate-hz 5000000 --seconds 1 --pattern-mode alt-5a --pattern-frequency-hz 10000 --quiet
```

Second clean run:

- `rx_overflow = 0`
- `comp_overflow = 0`
- `usb_overflow = 0`
- `raw_path_avg_us = 82`
- `raw_direct_pack_avg_us = 66`
- PC observed throughput: 11.17MB/s

Normal LA streaming behavior did not regress in the verified run.

## Conclusion

ESP32-P4 PARLIO + BitScrambler can sustain 40MHz x 16ch raw capture at the front end when the callback only counts bytes. That supports a front-end product claim that the receive hardware path can observe an 80MB/s raw stream.

Current software copy-to-PSRAM does not cleanly sustain 40MHz x 16ch. It is good through 20MHz in the tested configuration, but 40MHz saturates the callback/PSRAM-copy path enough that USB control start/stop is not reliable.

This supports a product claim of 40MHz raw front-end capture feasibility, not continuous or software-copy-backed 40MHz memory capture yet.

## Recommended next patch

Add a hardware-bounded burst mode that stops without depending on USB control responsiveness while the 40MHz ISR is running. Good options:

- PARLIO/direct DMA ownership benchmark if `indirect_mount=false` can be used without breaking no-gap semantics.
- A separate benchmark that auto-stops at buffer-full from a low-priority task signaled by the ISR, avoiding continuous overflow after PSRAM fills.
- Larger DMA block ownership rotation so the ISR does not copy 2048 bytes into PSRAM every partial callback.

