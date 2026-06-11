# QSPI/OSPI Gapless RX Root Cause

Date: 2026-06-11

## Goal

HB Probe LA needs a no-gap continuous sampling clock:

- PARLIO path: 16ch at 40 MHz, already validated as continuous.
- QSPI target: 4ch at 80 MHz.
- OSPI DDR target: 8ch at 160 MHz equivalent.

The hard requirement is infinite receive with no SCK gap.

## Current Measurement

Firmware under test: `code/hbprobe/main/main.c`, mode `raw_empty_conf_ring_80mhz`.

Capture analyzed:

- `capture/qspi_sct/qspi_empty_conf_ring_ch3_80mhz_500Ms_vth0p9_20260611_131717.sr`
- Signal: CH3 / SCK
- LA threshold: 0.9 V
- Analysis script: `skill/waveform_stats.py`

Important result when analyzed as a 40 MHz waveform:

- `cycles measured: 39984798`
- `burst count: 611`
- Normal burst length: `65528` rising edges, about `1638.200 us`
- Typical segment boundary: `rise_to_rise=274.000 ns`
- Extra gap over the nominal 25 ns period: `249.000 ns`
- Result: FAIL for no-gap sampling

The current raw SCT firmware creates an effectively repeating segmented transfer, but SCK stops at every segment boundary.

## Why The Segment Is 65528 Edges

ESP32-P4 GP-SPI master data length is bounded by `SPI_MS_DATA_BITLEN`.

From current IDF source:

- `G:\esp32-s3\esp-idf\components\soc\esp32p4\register\hw_ver3\soc\spi_reg.h`
- `SPI_MS_DATA_BITLEN` is an 18-bit field, value is `bit_num - 1`.
- Maximum data phase is therefore `0x40000` bits = 262144 bits.

For QSPI, 262144 bits corresponds to 65536 SCK cycles. The measured `65528` rising edges is consistent with running one near-maximum GP-SPI data phase per segment.

This means a single GP-SPI master data phase cannot be infinite. Continuing past this limit requires segmented transfer, and segmented transfer enters CONF state.

## Why The 249 ns Gap Exists

ESP32-P4 TRM section 43.5.9.5 defines GP-SPI2 master DMA-controlled configurable segmented transfer.

Key TRM points from extracted pages:

- `skill/trm_spi_page_2224.txt`: configurable segmented transfer exists only for GP-SPI2 master; a single transfer is implemented by skipping the CONF state.
- `skill/trm_spi_page_2225.txt`: before each segment starts, hardware reconfigures registers from `Conf_buf n` during CONF state.
- `skill/trm_spi_page_2226.txt`: TX DMA chain carries CONF buffers and optional TX buffers; RX DMA chain carries RX buffers.
- `skill/trm_spi_page_2228.txt`: `SPI_USR_CONF_NXT` must be set for non-final segments.
- `skill/trm_spi_page_2228.txt`: CONF-state CS high time is about `(SPI_CONF_BITLEN + 5) * T_AHB_CLK`; minimum is 62.5 ns at 80 MHz AHB when `SPI_CONF_BITLEN = 0`.

The current firmware already uses the minimum useful configuration:

- `SPI_CONF_BITLEN = 0`
- one-word CONF buffer
- empty bitmap, so no segment registers are updated
- TX CONF descriptor ring and RX data descriptor ring
- `usr_conf_nxt = 1`

The remaining measured gap is therefore not FreeRTOS, CPU latency, TinyUSB, or ISR latency. It is the GP-SPI segmented-transfer state machine leaving the data phase, checking/loading the CONF buffer, validating the magic value, and entering the next data phase.

`SPI_CONF_BITLEN = 0` minimizes the programmable CS high portion. It does not remove CONF state itself.

## Why PARLIO Can Be Gapless

PARLIO RX is architecturally different.

In the IDF PARLIO RX driver:

- `G:\esp32-s3\esp-idf\components\esp_driver_parlio\src\parlio_rx.c`
- `parlio_rx_mount_transaction_buffer()` links infinite RX DMA nodes as a ring with `GDMA_FINAL_LINK_TO_HEAD`.
- `partial_rx_en` maps to `transaction.flags.infinite`.

PARLIO RX clock generation remains active while GDMA cycles through RX descriptors. Descriptor wrap does not force the PARLIO sample clock generator into a new bus transaction state.

GP-SPI master is different: SCK is generated only during the configured SPI data phase. At the data-length limit, GP-SPI must leave the data phase. Segmented transfer resumes it, but only after CONF state.

This is why PARLIO can be no-gap while GP-SPI master SCT shows a deterministic segment gap.

## Other ESP32 IDF Implementations

Current local IDF: `G:\esp32-s3\esp-idf`, revision `81c82aab`, described as `v6.0.1-2-g81c82aab`.

Search results:

- ESP32-C2/C3/C6/H2/H21/S2/S3 define `SOC_SPI_SCT_SUPPORTED`.
- ESP32-P4 defines `SOC_SPI_SUPPORT_OCT`, but does not define `SOC_SPI_SCT_SUPPORTED` in `soc_caps.h`.
- IDF `esp_driver_spi/src/gpspi/spi_master.c` implements SCT as queued multi-transaction CONF-buffer segmented transfer.
- IDF `esp_hal_gpspi/spi_hal_iram.c` formats a CONF buffer per segment and writes `seg_gap_len` where the target supports it.
- S2 has special code to increase the CONF base gap to about 2 us under some frequencies.

I did not find an IDF implementation that provides "GP-SPI master infinite data phase with no SCK gap". The official SCT model is segmented-configure-transfer, not a continuous clock generator.

## Can The 249 ns Gap Be Eliminated In GP-SPI Master SCT?

Current conclusion: no, not as a reliable product path.

What can be tried:

- Set `SPI_CONF_BITLEN` to the overflow edge values `0x3FFFB` to `0x3FFFF`. TRM says `SPI_CONF_BITLEN + 5` overflows above `0x3FFFA`. This may reduce only the programmable CS-high component from the 62.5 ns minimum to 0 to 4 AHB cycles, if hardware accepts it.
- Keep the empty CONF bitmap and one-word CONF ring, which is already implemented.
- Increase segment size to the `SPI_MS_DATA_BITLEN` maximum to reduce how often the gap occurs.

Limits:

- These do not skip CONF state.
- Even if the overflow edge reduces part of the gap, the measured 249 ns also includes fixed state-machine/DMA/magic handling.
- QSPI/OSPI DDR makes each segment shorter in time for the same 262144-bit data-length counter, so the gap becomes more frequent in time at higher effective sample rates.

Therefore GP-SPI2 master SCT should be treated as unsuitable for the final no-gap LA clock source unless a new undocumented register behavior is proven by measurement.

## Plausible Product Directions

1. Keep PARLIO for the guaranteed no-gap path.

   This already matches 16ch at 40 MHz and is the strongest ESP32-P4-native path.

2. Test GP-SPI slave segmented RX with an external continuous SCK.

   TRM says GP-SPI slave supports 1-bit, 2-bit, 4-bit quad SPI, and QPI modes. Slave segmented transfer can continue until an explicit end command. In this architecture, SCK is generated externally, so the P4 does not create the gap.

   Risk: this changes the front-end. It also does not directly solve OSPI 8-bit DDR, because the slave section found so far describes up to quad/QPI.

3. Use a small FPGA/CPLD as the QSPI/OSPI LA PHY/front-end.

   The FPGA can generate/capture a truly continuous 80/160 MHz sampling clock, buffer/pack data, and present it to P4 through PARLIO or another flow-controlled bus.

4. Do not rely on MSPI/cache/flash controller as the final LA RX engine unless a separate test proves continuous externally visible clock.

   MSPI is built for memory transactions, not generic infinite acquisition. It is likely burst-oriented and coupled to cache/PSRAM behavior.

## Next Verification Steps

1. Run a minimal `SPI_CONF_BITLEN` overflow sweep:
   `0`, `0x3FFFB`, `0x3FFFC`, `0x3FFFD`, `0x3FFFE`, `0x3FFFF`.

   Measure whether the 249 ns segment gap changes. This is a bounded experiment; it cannot prove product viability unless it reaches true no-gap.

2. Build a minimal GP-SPI slave QPI RX test:
   external SCK continuous, CS held low, DMA RX descriptor ring, no CPU in hot path.

3. If slave QPI cannot satisfy the product target, move 80 MHz x 4ch and OSPI DDR requirements to an external front-end and feed P4 through PARLIO.
