# LA direct raw-buffer readback segment fix

Date: 2026-06-17

## Base

- Previous local commit: `18525b4 tooling: add macos p4 workflow skill`

## Problem

Direct PSRAM raw-buffer captures used `indirect_mount=false`, so PARLIO/GDMA wrote into an app-owned PSRAM payload. The host readback path treated `payload[0..raw_mem_bytes_observed]` as one continuous valid byte stream.

That assumption was wrong for the current partial/direct setup. Callback data arrived as discrete `edata->data` regions, while unread/unused regions in the physical payload could appear as long zero spans in exported `.sr/.dsl` files. This produced apparent periodic gaps such as the previously observed ~44 us holes.

## Changes

- Added a direct raw-buffer segment table in `hbprobe_la.c`.
- In the PARLIO partial callback, direct raw-buffer mode records each valid `edata->data` offset and length.
- `HBPROBE_REQ_LA_RAW_MEM_READ` now copies a logical stream by concatenating recorded segments, instead of reading the physical PSRAM payload linearly.
- Normal LA streaming, PRLE, RLE/RAW/AUTO policy, BitScrambler code, and USB streaming protocol were not changed.
- Fixed the macOS workflow script to run ESP-IDF shell commands under `zsh` and to print command output on failure.

The segment table is `4096 * 8 = 32768` bytes of static RAM. This covers 8 MB-class direct captures at the observed callback sizes.

## Validation

Build:

- `idf.py build`: pass

Flash/recovery:

- Flashed via `/dev/cu.usbmodem11101`.
- Cleared `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT` bit 2.
- USB Serial/JTAG hard reset returned the HBProbe app.

Counter12 direct raw-buffer tests:

| Test | rx-bytes | long_runs | run_max | rx_overflow | edata_oor | descriptor_wrap | callback-window rate |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| before segment copy | 4096 | 128 | 1984 samples | 0 | 0 | 0 | ~39.2 MB/s |
| after segment copy | 4096 | 0 | 40 samples | 0 | 0 | 0 | ~39.2 MB/s |
| after segment copy | 32768 | 0 | 40 samples | 0 | 0 | 0 | ~76.8 MB/s |

Generated captures:

- `capture/la_counter_gap_20260617/task0_segment_rx4096_verify_40msps.sr`
- `capture/la_counter_gap_20260617/task0_segment_rx32768_verify_40msps.sr`

Normal 5 MHz streaming regression:

- First run had intermittent `rx_overflow=3`, `comp_overflow=0`, `usb_overflow=0`.
- Immediate retry was clean: `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`.
- This intermittent queue pressure predates the readback segment fix and remains a separate investigation item.

## Remaining Work

- Task3 is not complete. The 12-bit counter capture has no long gaps after this fix, but counter transition validation still fails because the observed state sequence does not increment by 1 in logical channel order.
- Next step: fix/verify counter12 channel mapping or PARLIO TX pattern packing so the 12-bit sequence passes.
