# Internal RAM Usage and RX Buffer Trim

Date: 2026-06-16

Base commit: `70bf27f la: split prle psram blocks into staging chunks`

## Questions Answered

### IRAM hot code

Current `idf.py size` reports:

- `.iram0.text`: 92694 bytes

Largest IRAM symbols are mostly cache-off/ISR paths and selected hot LA/SWD helpers:

| Symbol | Size | Role |
|---|---:|---|
| `esp_psram_impl_enable` | 2412 B | PSRAM init/cache-sensitive setup |
| `hbprobe_la_parlio_partial_cb` | 2090 B | PARLIO partial receive ISR callback |
| `hbprobe_la_word_rle_estimate_16x4_u64_mask` | 2058 B | 16ch group-major RLE entropy estimate |
| `hbprobe_swd_spi_transfer_fast` | 1420 B | SWD SPI assist fast transfer |
| `hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range` | 1088 B | 2ch-pair u64 PRLE scan |
| `gdma_link_mount_buffers` | 828 B | GDMA descriptor mount |
| `parlio_rx_mount_transaction_buffer` | 430 B | PARLIO RX transaction mount |
| `gdma_default_rx_isr` / PARLIO callbacks | ~1 KB total | RX ISR dispatch |
| SPI flash/MSPI/clock/cache functions | several KB | cache-disabled flash/PSRAM critical paths |

Important call chains:

1. PARLIO RX no-gap partial path:

```text
GDMA RX interrupt
  -> gdma_default_rx_isr()
    -> parlio_rx_default_desc_done_callback()
      -> hbprobe_la_parlio_partial_cb()
```

`hbprobe_la_parlio_partial_cb()` must be IRAM because IDF rejects `on_partial_receive` callbacks outside IRAM.

2. 40MHz PRLE direct-internal-pair encoder:

```text
hbprobe_la_prle_encode_task()
  -> hbprobe_la_prle_pair_worker() on core0
  -> local pair range on encode task core
    -> hbprobe_la_prle_pair_encode_range()
      -> hbprobe_la_word_rle_scan_16x4_pair_u64_fast_range()
      -> hbprobe_la_word_rle_estimate_16x4_pair_u64_mask()
```

The inner PRLE pair scan/estimate functions are in IRAM intentionally. They are not ISR-only, but keeping them in IRAM reduces flash/cache stalls in the 40MHz path.

3. SWD fast path:

```text
USB DAP OUT complete
  -> la_xfer_cb()
    -> DAP_queue_execute_buf()
      -> DAP_ProcessCommand()
        -> DAP_SWD_Transfer()
          -> SWD_Transfer()
            -> SWD_TransferFast* / SWD_TransferDedicSpiData32()
              -> hbprobe_swd_spi_transfer_fast()
              -> hbprobe_swd_spi_prepare_data_in_bits()
              -> hbprobe_swd_spi_bits_in_dedicated()
```

Only the dedicated/SPI assist helpers and some callback glue are in IRAM. Large CMSIS-DAP/SW_DP fallback code still lives in flash.

### `.data` allocation

Current `.dram0.data`: 82886 bytes.

Main internal `.data` consumer:

| Symbol | Size | Meaning |
|---|---:|---|
| `_vendord_epbuf` | 65536 B | TinyUSB vendor class software EP buffer |
| `s_retention` | 2724 B | ESP-IDF retention data |
| `clock_icg_config` | 1408 B | clock config table |
| `_cdcd_epbuf` | 1024 B | TinyUSB CDC class EP buffer |
| `s_swo_rmt_symbols` | 1024 B | SWO RMT symbol buffer |
| assorted IDF/peripheral tables | remaining | SoC, USB, flash, clock, errno, descriptors |

`_vendord_epbuf` is not a USB hardware FIFO. It is the TinyUSB vendor class software endpoint buffer:

```c
vendord_epbuf_t _vendord_epbuf[CFG_TUD_VENDOR]
```

With current config:

```text
CONFIG_TINYUSB_VENDOR_COUNT=1
CONFIG_TINYUSB_VENDOR_RX_BUFSIZE=0
CONFIG_TINYUSB_VENDOR_TX_BUFSIZE=0
CONFIG_TINYUSB_VENDOR_EPSIZE=32768
```

`vendord_epbuf_t` contains one EP OUT buffer and one EP IN buffer, so `32768 * 2 = 65536` bytes. The DWC2 hardware FIFO is separate hardware state, not this RAM symbol.

This 64KB is a strong candidate for future removal or reduction, but `main.c` still references `tud_vendor_n_*()` in legacy source/echo paths, so it should be removed in a separate patch with a focused USB regression test.

### `s_tx_buf`

`s_tx_buf` is a 32768-byte application source-mode pattern buffer:

```text
source_submit_ep(ep)
  -> usbd_edpt_xfer(..., s_tx_buf, sizeof(s_tx_buf))
```

It is used by `HBPROBE_MODE_SOURCE` to continuously submit the same 32KB pattern to DAP/bridge/LA IN endpoints for USB throughput/source testing. CDC source mode copies a 4KB slice from it into `s_cdc_tx_buf`.

It is not an endpoint FIFO and not part of normal LA streaming or DAP command responses.

## Change Made

Trimmed custom vendor OUT receive buffers in `main.c`:

| Buffer | Old | New |
|---|---:|---:|
| DAP OUT RX | 8192 B | 4096 B |
| Bridge OUT RX | 8192 B | 4096 B |
| Bridge1 OUT RX | 8192 B | 4096 B |
| LA OUT RX | 8192 B | 1024 B |

`sink_submit_out_ep()` now submits the correct length for each endpoint instead of one shared `RX_CHUNK`.

Rationale:

- DAP packet size is currently 512 B, so 4KB keeps margin.
- Bridge OUT path can start at 4KB and move larger buffering to PSRAM later if needed.
- LA OUT is control-like and does not need an 8KB bulk buffer today.

## Size Impact

Before:

```text
DIRAM used: 481640 B
DIRAM remain: 94824 B
.dram1.bss: 305160 B
```

After:

```text
DIRAM used: 462188 B
DIRAM remain: 114276 B
.dram1.bss: 285704 B
```

Static internal RAM saved: about 19456 bytes.

Runtime PRLE 40MHz 8MB run after the trim:

```text
internal_free/largest = 169232 / 106496
```

Previous comparable run before the trim:

```text
internal_free/largest = 149776 / 86016
```

## Tests

Build:

- `idf.py build`: pass

Flash:

- `/dev/cu.usbmodem11101`: pass

PRLE 40MHz direct-internal-pair, 16ch, 8MB:

- pass
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_completed_blocks=256`
- `direct_encoded_blocks=256`
- `psram_block_bytes=65024`

Normal 5MHz streaming:

- first run reproduced the known intermittent issue:
  - `rx_overflow=2`
  - `comp_overflow=0`
  - `usb_overflow=0`
- clean retry passed:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`

This matches the previously documented first-run normal streaming issue and does not point to the RX buffer trim.

## Next Candidates

1. Reduce or remove `_vendord_epbuf` by replacing legacy `tud_vendor_n_*()` paths with the custom DAP/bridge/LA driver paths, or lowering `CONFIG_TINYUSB_VENDOR_EPSIZE`.
2. Revisit `s_tx_buf` size if source-mode 32KB transfers are no longer required.
3. Move noncritical SWD/DAP fallback code out of IRAM only after measuring SWD performance impact.
4. Keep the intermittent 5MHz normal streaming overflow as a separate task.
