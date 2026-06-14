# PSRAM 200MB/s Benchmark and Optimization

Date: 2026-06-14
Base commit: e731f25

## Goal

Raise practical ESP32-P4 PSRAM throughput toward a first target of 200 MB/s, without changing USB or LA streaming paths.

## Files changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Added two benchmark-only vendor commands:

- `psram-dma-ring-bench`: direct AXI GDMA M2M ring benchmark, bypassing `esp_async_memcpy()`.
- `psram-dma2d-bench`: direct DMA2D M2M benchmark using 1D descriptors.

Both paths allocate temporary buffers, run a bounded transfer, return status over the existing control path, and free buffers. No USB streaming, LA capture, RLE, RAW packing, or protocol data path was changed.

## Current clock state

Verified after reverting the failed 400 MHz experiment:

- CPU: 360 MHz
- APB: 90 MHz
- PSRAM: 200 MHz DDR, hex data mode enabled
- Flash: 40 MHz DIO

Attempting `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_400=y` built successfully but this ESP32-P4 rev v1.3 board did not enumerate the hbprobe USB device after reset. It was reverted to 360 MHz.

## Results

8 MiB active DMA transfer, `--dma-burst 128`, verification enabled.

| Engine | Direction | Result |
| --- | --- | ---: |
| AXI GDMA ring | internal -> PSRAM write | 179.816 MB/s |
| DMA2D | internal -> PSRAM write | 620.138 MB/s |
| DMA2D | PSRAM -> internal read | 285.269 MB/s |
| DMA2D | PSRAM -> PSRAM copy output | 189.942 MB/s |
| DMA2D | PSRAM -> PSRAM external payload | 379.884 MB/s |

DMA2D burst sweep for PSRAM->PSRAM showed 128-byte bursts are required for best p2p copy-output rate. Smaller bursts were much slower.

## Conclusion

The 200 MB/s target is met for the important raw-buffer capture direction: writing into PSRAM. DMA2D reaches about 620 MB/s for internal-to-PSRAM and about 285 MB/s for PSRAM-to-internal.

PSRAM-to-PSRAM copy-output remains just below 200 MB/s because it consumes both read and write bandwidth. The observed 190 MB/s output corresponds to about 380 MB/s total external PSRAM payload.

## Notes

- AXI GDMA ring still plateaus near 180 MB/s at 360 MHz CPU / 90 MHz APB.
- Reducing GDMA descriptor segmentation with whole-buffer mounting did not materially improve throughput.
- DMA2D uses one descriptor for PSRAM->PSRAM 8 MiB transfers, removing GDMA's 4095-byte descriptor split overhead.
- The 400 MHz CPU path is not safe on this rev v1.3 board as currently configured.

## Next steps

- Use DMA2D for future PSRAM staging/copy benchmarks where possible.
- For production raw LA capture, prefer direct PSRAM DMA write paths; this benchmark shows the PSRAM write side has enough headroom.
- If p2p copy-output must exceed 200 MB/s, investigate DMA2D read-side tuning or rev3 silicon with 400 MHz CPU / 100 MHz APB and possibly higher supported PSRAM clock.
