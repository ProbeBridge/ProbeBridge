# 2026-06-16 SWD Dedicated Marker Timing

## Goal

Set ESP32-P4 GPIO48 (LA CH0) and GPIO45 (LA CH1) as dedicated GPIO marker outputs in the SWD transfer hot path, then measure the overhead of different SWD transfer segments.

## Firmware Changes

- Dedicated GPIO bundle is now limited to four channels:
  - dedicated CH0: SWCLK, GPIO7
  - dedicated CH1: SWDIO, GPIO8
  - dedicated CH2: marker, GPIO45, intended LA CH1
  - dedicated CH3: transfer stage/window, GPIO48, LA CH0
- nRESET GPIO6 was removed from the dedicated bundle and remains normal GPIO. It is not in the per-bit SWD hot path.
- `HBPROBE_SWD_STAGE_SET/CLR()` now toggles GPIO48 through dedicated GPIO when the dedicated path is active.
- `HBPROBE_SWD_MARKER_SET/CLR()` now toggles GPIO45 through dedicated GPIO when the dedicated path is active.

The previous intermediate five-channel mapping was wrong for ESP32-P4 high-speed dedicated GPIO usage because it consumed SWCLK, SWDIO, nRESET, marker, and stage. The corrected mapping keeps only the two SWD hot-path lines plus the two measurement markers.

## Build And Flash

- Build command: `. G:\esp32-s3\esp-idf\export.ps1; cmake --build build -j 8`
- Flash command: `. G:\esp32-s3\esp-idf\export.ps1; idf.py -p COM23 flash`
- Result: build and flash succeeded.
- Image: `code/hbprobe/build/hbprobe.bin`, size `0x92d70`.

Build still reports unused PSRAM benchmark warnings. Those warnings are from the existing PSRAM benchmark-disabled code path and were not changed by this task.

## Dedicated Status

After switching to `dedic-spi-data34`:

```text
io_mode=9
dedicated_enabled=1
dedicated_out_mask=15
dedicated_in_mask=15
dedicated_init_err=0
requested_hz=32000000
actual_khz=26666
```

This confirms the active dedicated bundle has four bits only.

## Captures

Primary SWD capture:

- `skill/captures/swd_dedic4_ch0_ch1_spi34_32m_iter5_20260616_101326.sr`
- `skill/captures/swd_dedic4_ch0_ch1_spi34_32m_iter5_20260616_101326.dsl`
- `skill/captures/swd_dedic4_ch0_ch1_spi34_32m_iter5_20260616_101326.swd.txt`
- `skill/captures/swd_dedic4_ch0_ch1_spi34_32m_iter5_20260616_101326.stage_ch1.txt`
- `skill/captures/swd_dedic4_ch0_ch1_spi34_32m_iter5_20260616_101326.stage_ch1.csv`
- `skill/captures/swd_dedic4_ch0_ch1_spi34_32m_iter5_20260616_101326.decode_segments.txt`

GPIO marker diagnostics:

- `skill/captures/gpio48_ch0_square_1khz_20260616_101434.sr`
- `skill/captures/gpio45_scan_ch0_ch7_square_10hz_20260616_101729.sr`
- `skill/captures/gpio45_hold_high_ch0_ch7_20260616_101800.sr`
- `skill/captures/gpio45_hold_low_ch0_ch7_20260616_101830.sr`

## Measurements

SWD command:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedic-spi-data34 --clock-khz 10000 --mode-clock-khz 32000 --iterations 5 --swd-request 0x02 --keep-mode
```

Functional result:

```text
ack ok/wait/fault/error/protocol=5/0/0/0/0
last_ack=0x01
last_data=0x6ba02477
```

CH0/GPIO48 transfer window:

```text
windows transfer=6
valid IDCODE transfer windows=5
steady-state transfer width: min=3792.0 ns, median=3820.0 ns, max=3880.0 ns
```

CH1/GPIO45 marker:

```text
stage=0 high windows
```

GPIO45 did not show a waveform in the external capture, even with:

- 1 kHz GPIO45 square wave at 1.4 V threshold
- 1 kHz GPIO45 square wave at 0.9 V threshold
- 10 Hz GPIO45 square wave scanned on CH0..CH7
- GPIO45 hold-high versus hold-low comparison

GPIO48/CH0 did show the expected 1 kHz square wave, so the capture setup and CH0 path are valid. GPIO45 is also an EMAC PHY RXDV-capable pad on ESP32-P4 and may be externally driven/occupied on the function EV board. The current evidence says GPIO45 is not usable as an external marker on the connected setup.

Because CH1 was not externally visible, segment timing below is derived from sigrok SWD decoder sample ranges plus the CH0 transfer window.

Steady-state IDCODE read segments, excluding the first setup outlier:

| Segment | Min | Median | Max |
| --- | ---: | ---: | ---: |
| transfer window | 3792.0 ns | 3820.0 ns | 3880.0 ns |
| request annotation width | 516.0 ns | 522.0 ns | 572.0 ns |
| request end -> ACK start | 148.0 ns | 154.0 ns | 156.0 ns |
| ACK width | 124.0 ns | 128.0 ns | 148.0 ns |
| ACK end -> data start | 892.0 ns | 898.0 ns | 916.0 ns |
| data width | 932.0 ns | 932.0 ns | 932.0 ns |
| data end -> transfer end | 1072.0 ns | 1100.0 ns | 1112.0 ns |

The largest measured software gaps remain:

- ACK end to data start: about 0.9 us.
- Data end to transfer end: about 1.1 us.

## Conclusion

The dedicated bundle has been corrected from an invalid five-line design to a four-line design. SWD IDCODE reads still pass in `dedic-spi-data34` mode with GPIO48 dedicated transfer-window marking visible on LA CH0.

GPIO45 did not appear on LA CH1 or CH0..CH7 during independent GPIO tests, so the requested second marker could not be used as external timing evidence on this setup. The segment timing in this report is therefore based on SWD decoder ranges, not CH1 marker pulses.

## Next Steps

- Move the second marker to a confirmed visible pad/channel, or disconnect/disable the board-level function driving GPIO45 if GPIO45 must be used.
- After a visible second marker is available, add more fine-grained pulses around:
  - request end to turnaround setup
  - ACK sample end to SPI RX trigger
  - SPI RX done to data unpack
  - parity/turnaround/output restore
- Continue reducing the two largest gaps: ACK-to-data and data-to-transfer-end.
