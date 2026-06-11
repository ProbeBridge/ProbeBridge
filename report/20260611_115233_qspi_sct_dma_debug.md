# ESP32-P4 GP-SPI2 QSPI SCT DMA Debug Report

Date: 2026-06-11 11:52

## Scope

Continue raw GP-SPI2 QSPI SCT testing for continuous SCK. Marker GPIO48 remains disabled. External capture uses CH3 on SCK.

## Key Findings

- `204 us` SCK at 40 MHz corresponds to one `4092 byte` QSPI RX segment.
- With GDMA link item alignment set to 4 bytes, AXI DMA stopped after the first descriptor:
  - `tx_raw=0x7`
  - `rx_raw=0x9`
  - descriptor error present.
- Changing GDMA link item alignment to 16 bytes removed descriptor errors and allowed TX/RX DMA descriptor state to advance through the ring.
- Removing `DMA_INT_ENA/DMA_INT_CLR` and unknown bitmap bit 14 from the SCT CONF buffer did not break DMA progress.
- Setting `SPI_CONF_BITLEN=0` did not change the observed DMA progress behavior.

## Current Firmware State

- Raw GP-SPI2 QSPI SCT mode.
- Clock target: 80 MHz.
- SCK: GPIO32.
- Marker: disabled.
- GDMA link item alignment: 16 bytes.
- SCT CONF buffer:
  - `RAW_SCT_CONF_WORDS=13`
  - bitmap `0x0fff`
  - includes registers through `DMA_CONF` only.
- Segment size increased for boundary visibility:
  - `RAW_SCT_SEGMENT_BYTES=32764`
  - `RAW_SCT_SEGMENTS=8`
  - RX descriptors: 72 total.
- CONF ring cache sync size aligned to 64 bytes to avoid `esp_cache_msync()` abort.

## Serial Evidence

Current firmware boots and stays running:

```text
mode=raw_ring_80mhz actual_clock_khz=80000 segment_bytes=32764 ring_segments=8 tx_desc=8 rx_desc=72 conf_bytes=52
mode=raw_ring_80mhz t=1 cmd_usr=1 seg_done=0 magic_err=0 in_full=0 out_empty=0 rx_wfull=0 trans_done=0
```

AXI DMA reports no descriptor error after the 16-byte alignment change, and TX/RX descriptor addresses continue moving in the ring.

## Validation Needed

Capture CH3/SCK after reset:

- If only one segment appears, expected pulse width is about `819 us` at 80 MHz QIO.
- If the waveform is longer than `819 us`, the SCT boundary is being crossed and the next measurement should check for inter-segment gaps.
- If the waveform remains near `204 us`, the running image or captured signal path does not match the current `32764 byte` segment firmware and should be rechecked.

## Update: 2-Segment Finite Test

After external capture showed `1.6 ms @ 40 MHz`, the pulse matched exactly one `32764 byte` QIO RX segment at 40 MHz. The test was changed from an infinite ring to a finite 2-segment chain:

- `RAW_SCT_SEGMENTS=2`
- segment0 `usr_conf_nxt=1`
- segment1 `usr_conf_nxt=0`
- final TX/RX GDMA descriptors link to NULL instead of HEAD

Serial output confirms that the finite transaction completes:

```text
mode=raw_ring_80mhz actual_clock_khz=80000 segment_bytes=32764 ring_segments=2 tx_desc=2 rx_desc=18
mode=raw_ring_80mhz t=1 cmd_usr=0 seg_done=1 magic_err=0 in_full=1 out_empty=0 rx_wfull=0 trans_done=1
```

Next external check:

- If CH3/SCK is about `3.2 ms @ 40 MHz`, finite SCT crosses segment0 -> segment1.
- If CH3/SCK remains about `1.6 ms @ 40 MHz`, P4 consumed both CONF descriptors but only emitted one data phase.
