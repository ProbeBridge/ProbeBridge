# ESP32-P4 GP-SPI2 QSPI SCT RX-Only Fix

Date: 2026-06-11 12:09

## Scope

Execute the first-stage repair plan for raw GP-SPI2 QSPI SCT RX-only transfers.

## Changes

Updated `code/hbprobe/main/main.c`:

- Kept finite two-segment raw SCT test:
  - `RAW_SCT_SEGMENT_BYTES = 32764`
  - `RAW_SCT_SEGMENTS = 2`
- Saved the SPI clock register before releasing `spi_master`, then restored that clock in the raw SCT path.
- Moved raw CONF ring creation after raw SPI register preparation so the CONF buffer copies the intended clock and data-line state.
- Changed CONF buffer to include DMA interrupt enable/clear words:
  - `RAW_SCT_CONF_WORDS = 15`
  - `RAW_SCT_CONF_BYTES = 60`
- Matched the IDF RX-only SCT data phase:
  - `USR_MISO = 1`
  - `USR_MOSI = 0`
  - `DMA_RX_ENA = 1`
  - `DMA_TX_ENA = 0` inside per-segment `SPI_DMA_CONF`
- Set both QSPI line mode bits:
  - `FREAD_QUAD = 1`
  - `FWRITE_QUAD = 1`
- Corrected P4 CONF bitmap from `0x7fff` to `0x3fff`.
  - Reason: P4 TRM BM table and IDF `SOC_SPI_SCT_BUFFER_NUM_MAX` comments indicate `1-word-bitmap + 14-word-regs`.
  - `0x7fff` declares an extra bit beyond the 14 register words and was consistent with the external `4.9 ms @ 40 MHz` result, which equals three `32764 byte` QSPI segments.

## Build and Flash

Build passed:

```text
hbprobe.bin binary size 0x390c0 bytes
```

Flash to COM23 passed:

```text
Hash of data verified.
Hard resetting via RTS pin...
Done
```

## Runtime Confirmation

Serial output after the final bitmap correction:

```text
mode=raw_ring_80mhz phase=release_spi_driver driver_actual_clock_khz=80000 driver_clock_reg=0x80003043
mode=raw_ring_80mhz actual_clock_khz=80000 segment_bytes=32764 ring_segments=2 tx_desc=2 rx_desc=18 conf_bytes=60 magic=2 conf0=0x20003fff conf3=0x80003043 conf4=0x1000a000 conf12=0x08180003 conf13=0x00002000 conf14=0xffffffff
mode=raw_ring_80mhz t=1 cmd_usr=0 seg_done=1 magic_err=0 in_full=1 out_empty=0 rx_wfull=0 trans_done=1
```

## External Validation Needed

The user reported the intermediate `0x7fff` build produced `4.9 ms @ 40 MHz`, which matches three segments:

```text
3 * 32764 * 8 / 4 / 40e6 = 4.915 ms
```

The current `0x3fff` build should be recaptured on CH3/SCK.

Expected outcomes:

- If finite stop now works at 40 MHz: about `3.276 ms`.
- If the clock is actually 80 MHz: about `1.638 ms`.
- If it remains about `4.9 ms`, then the next likely issue is not bitmap length; it is final-segment `USR_CONF_NXT` not stopping the SCT state machine, and the next diagnostic should print both segment CONF USER words and try `SPI_RX_EOF_EN`/descriptor-end behavior separately.
