# ESP32-P4 GP-SPI2 QSPI SCT 1.6 ms Root Cause

Date: 2026-06-11 12:00

## Observation

External capture still shows about `1.6 ms @ 40 MHz`.

For the current finite two-segment raw SCT test:

- `RAW_SCT_SEGMENT_BYTES = 32764`
- QSPI data width = 4 bits per SCK
- one segment duration at 40 MHz:
  - `32764 * 8 / 4 / 40e6 = 1.638 ms`

So the waveform is exactly one segment. The second segment is not entering a valid data phase.

## Firmware Evidence

The latest serial evidence from the finite two-segment test showed:

```text
cmd_usr=0 seg_done=1 magic_err=0 trans_done=1 in_full=1
```

This means:

- the CPU-triggered SPI transaction ended;
- SCT did not report a magic error;
- GDMA descriptor alignment errors were already removed by 16-byte descriptor alignment;
- both CONF descriptors can be consumed, but only one SCK data burst is externally visible.

This points away from a GDMA descriptor alignment problem and toward an invalid or incomplete per-segment SPI CONF state.

## Code vs Official IDF SCT Logic

The current hand-built CONF buffer in `code/hbprobe/main/main.c` differs from IDF SCT logic in several important places:

1. Current RX-only data phase still sets `DMA_TX_ENA = 1`.
   - Current code: `dma_rx_ena = 1`, `dma_tx_ena = 1`.
   - IDF SCT LL behavior for RX-only is:
     - if `tx_bitlen == 0`: clear `USR_MOSI` and clear `DMA_TX_ENA`;
     - if `rx_bitlen != 0`: set `USR_MISO`, set `DMA_RX_ENA`, set `MS_DATA_BITLEN`.
   - TRM says TX data after CONF is optional. Therefore an RX-only segment should not require TX data descriptors.

2. Current QSPI line-mode programming is incomplete.
   - Current code sets `FREAD_QUAD = 1`.
   - Current code clears `FWRITE_QUAD = 0`.
   - IDF SCT line-mode helper sets both read and write quad mode bits for 4-bit data mode.

3. Current CONF bitmap is reduced to `0x0fff`.
   - TRM BM table defines bits 0..13.
   - Official IDF init uses `0x7fff | magic << 28`.
   - Reduced bitmap is not necessarily invalid, but it is no longer equivalent to the official SCT path.

4. The firmware prints `actual_clock_khz=80000`, but the LA capture shows 40 MHz.
   - The raw SCT path is currently not proving that `GPSPI2.clock` is restored to the intended divider after releasing the spi_master driver.
   - The print is hardcoded and should be replaced with a register-derived value or removed.

## Most Likely Root Cause

The strongest root cause is that the RX-only SCT segment is configured as if TX DMA data is also required:

```text
USR_MOSI = 0
USR_MISO = 1
DMA_RX_ENA = 1
DMA_TX_ENA = 1
TX outlink = CONF buffers only, no TX data buffers
```

This is an inconsistent state. GP-SPI2 uses the TX DMA outlink stream for CONF buffers and optional TX data buffers. With `DMA_TX_ENA` enabled but no per-segment TX data descriptors, the first segment can still produce a burst from the initial state/FIFO behavior, but the next segment does not reliably start another data phase. That matches the observed result: SCT reports completion, but SCK shows only one segment.

## Fix Plan

First patch, minimal and testable:

1. Keep the finite two-segment test.
2. Generate CONF buffer closer to official IDF SCT:
   - bitmap `0x7fff`;
   - words for ADDR, CTRL, CLOCK, USER, USER1, USER2, MS_DLEN, MISC, DIN_MODE, DIN_NUM, DOUT_MODE, DMA_CONF, DMA_INT_ENA, DMA_INT_CLR;
   - magic value `0x2`;
   - `FREAD_QUAD = 1`;
   - `FWRITE_QUAD = 1`;
   - `USR_MISO = 1`;
   - `USR_MOSI = 0`;
   - `DMA_RX_ENA = 1`;
   - `DMA_TX_ENA = 0`;
   - `RX_EOF_EN = 0`;
   - segment0 `USR_CONF_NXT = 1`;
   - segment1 `USR_CONF_NXT = 0`.
3. Explicitly program or preserve the SPI clock divider before raw SCT starts; stop printing a hardcoded `80000`.
4. Rebuild and flash.
5. External check:
   - if clock is still 40 MHz, two segments should show about `3.276 ms`;
   - if clock is correctly 80 MHz, two segments should show about `1.638 ms`;
   - either case should show two data phases if segment boundary is crossed.

Fallback diagnostic if the first patch still shows one segment:

1. Add one dummy TX data descriptor per segment with a zero-filled DMA buffer.
2. Set `USR_MOSI = 1` and `DMA_TX_ENA = 1`.
3. Keep QSPI RX active.
4. If this immediately produces two SCK bursts, then P4 SCT requires a TX data stream to keep the master data phase alive despite TRM saying TX data is optional. In that case GP-SPI2 SCT is usable only with a cyclic dummy TX feed, or should be rejected for LA capture.

## Product Direction

For the final LA feature, GP-SPI2 SCT remains high risk because ESP-IDF v6.0.1 does not expose official SCT support for ESP32-P4 even though the TRM documents the hardware. The safer LA sampling path is still PARLIO RX + GDMA, but PARLIO must be put into a true continuous receive mode to remove the earlier finite-transaction refill gap.
