# SWO UART DMA RX Backend - 2026-06-09

## Change

- Added a second P4 SWO receive backend:
  - `0`: legacy ESP-IDF UART driver RX ring.
  - `1`: UHCI/GDMA UART RX backend.
- Added vendor control request:
  - `HBPROBE_REQ_SET_SWO_RX_BACKEND = 0x06`
  - `wValue=0`: legacy UART.
  - `wValue=1`: UHCI DMA RX.
- Added optional `DAP_SWO_Control` extension byte:
  - second byte `0x80`: legacy UART.
  - second byte `0x81`: UHCI DMA RX.
  - Standard one-byte `DAP_SWO_Control` remains compatible and does not override the vendor-selected backend.
- Extended SWO debug status now appends:
  - selected backend, active backend, UHCI started flag.
  - UHCI init/receive error.
  - UHCI partial/EOF event counts.
  - UHCI received bytes, software ring dropped bytes, ring high-water mark.

## Implementation Notes

- ESP-IDF `driver/uart.h` does not expose a direct RX DMA switch.
- The DMA backend uses ESP-IDF UHCI, which attaches GDMA to the selected UART port.
- DMA writes into an internal 8 KB DMA buffer; UHCI partial callbacks copy bytes into a 64 KB internal SRAM SWO ring.
- The current UHCI mode is continuous circular receive with no idle EOF, because idle EOF ended the DMA transfer before H750 SWO streaming started.
- Current limitation: after UHCI DMA is started, switching back to the legacy UART backend may require resetting P4, because the active UHCI RX transaction may keep the UART/UHCI controller busy.

## Verification

- P4 build: passed.
- P4 flash on COM23: passed, esptool verify OK.
- H750 SWO stream was controlled through SWD as before.
- LA captures were saved under `capture/h750_swo_dma/`.

## Results

| Backend | Requested baud | H750 actual | P4 actual | UART FIFO overflow | DMA dropped | UHCI bytes | LA median baud | Result |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| legacy UART | 4000000 | 4000000 | 4000000 | 13 | n/a | n/a | previous LA: 4000000 | FAIL |
| legacy UART | 5000000 | 5000000 | 5000000 | 0 | n/a | n/a | previous LA: 5000000 | PASS |
| UHCI DMA | 4000000 | 4000000 | 4000000 | 0 | 0 | 38272 | 4000000 | PASS |
| UHCI DMA | 5000000 | 5000000 | 5000000 | 0 | 0 | 40960 | 5000000 | PASS |

The MB/s value printed by `swo_active_debug_sweep.py` is windowed by OpenOCD `sleep` and can be inaccurate for short DMA windows. For this step, pass/fail is based on baud compatibility, UHCI/UART error counters, DMA ring dropped count, and LA-confirmed line rate.

## Files

- Script with backend selection: `skill/swo_active_debug_sweep.py`
- DMA quick result: `skill/swo_dma_backend_quick_results.json`
- DMA LA result: `skill/swo_dma_backend_la_results.json`
- DMA LA summary: `skill/swo_dma_backend_wave_summary.json`
- 4M DMA waveform: `capture/h750_swo_dma/swo_rate_4000000_20260609_142542.sr`
- 4M DMA DSView: `capture/h750_swo_dma/swo_rate_4000000_20260609_142542.dsl`
- 5M DMA waveform with valid LA baud summary: `capture/h750_swo_dma/swo_rate_5000000_20260609_142447.sr`
- 5M DMA DSView: `capture/h750_swo_dma/swo_rate_5000000_20260609_142447.dsl`

## Next Work

- Replace ISR copy into software ring with a lower-copy or zero-copy DMA chunk queue.
- Add an explicit UHCI RX abort/reset path if ESP-IDF exposes one or if a safe low-level reset is implemented.
- Re-run full SWO baud sweep using DMA backend after the abort/reset path is available.
