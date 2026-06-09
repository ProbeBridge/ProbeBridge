# SWD OpenOCD Throughput and DAP Queue Investigation

Date: 2026-06-09

## Conclusion

The current low SWD read/write throughput is dominated by OpenOCD/CMSIS-DAP round-trip behavior and the HBProbe firmware's single outstanding DAP request path, not by the small 64 KB or 112 KB test block size alone.

Using 1 MB SRAM or 16 MB QSPI as a larger payload will not expose the real SWD electrical limit until the DAP request pipeline is fixed. It will mainly measure repeated OpenOCD `load_image`/`dump_image` transactions over a single in-flight CMSIS-DAP command stream.

## Evidence

- USB HS raw bulk is already much faster than SWD OpenOCD traffic. Existing HBProbe stress results show raw IN/OUT traffic in the tens of MB/s.
- A fresh DTCM SRAM check at `0x20000000`, 128 KB, `adapter speed 1800`, SPI sequence mode enabled, measured:
  - write: `0.0524 MB/s`
  - read: `0.0523 MB/s`
  - verify: pass
- A 1 MB AXI SRAM check at `0x24000000` failed at `0x24080000`. This test did not use a RAM loader; it used OpenOCD `load_image`/`dump_image` direct SWD memory access. The failure address is exactly the end of the H750 AXI SRAM window declared by the Cube linker script:
  - `DTCMRAM`: `0x20000000`, `128K`
  - `RAM`: `0x24000000`, `512K`
  - `RAM_D2`: `0x30000000`, `288K`
  - `RAM_D3`: `0x38000000`, `64K`
  Therefore the board has about 1 MB SRAM total, but it is not one contiguous 1 MB range starting at `0x24000000`.
- `code/hbprobe/main/cmsis_dap/DAP_config.h` reports:
  - `DAP_PACKET_SIZE = 512`
  - `DAP_PACKET_COUNT = 8`
- The actual DAP USB path in `code/hbprobe/main/main.c` is single-buffered:
  - one `s_rx_dap_buf`
  - one `s_dap_resp_buf`
  - one `s_dap_request_len`
  - OUT endpoint is submitted again only after the DAP IN response completes.
- The SPI3 SWD sequence accelerator in `code/hbprobe/main/hbprobe_dap.c` is also not queued:
  - `queue_size = 1`
  - `spi_device_polling_transmit()`
  - max SPI sequence transfer size is `64` bytes

## Interpretation

`DAP_PACKET_COUNT=8` currently overstates the implemented behavior. The host may see that the probe supports multiple packets, but the firmware does not keep multiple DAP OUT transfers active and does not keep a ring of outstanding request/response packets. This explains the visible inter-frame gaps in the logic analyzer capture.

The current SPI3 mode accelerates only selected output bit sequences. SWD reads still include direction changes, ACK sampling, AP/DP turnaround, response assembly, and a USB command/response boundary. Therefore increasing SWCLK or increasing benchmark block length cannot by itself approach the expected high-speed SWD throughput.

## OpenOCD Loader Notes

- The OpenOCD `stm32h7x.cfg` target script does configure a built-in flash programming work area:
  - `work-area-phys = 0x20000000`
  - `work-area-size = 0x10000`
  - internal flash driver: `flash bank ... stm32h7x`
- This work area is for OpenOCD flash programming operations. It is not automatically used by plain `load_image` / `dump_image` memory benchmarks.
- The failed 1 MB SRAM benchmark at `0x24080000` therefore was not caused by a missing RAM loader. It failed because the test crossed the end of the valid 512 KB AXI SRAM window at `0x24000000`.
- Local Keil installation state:
  - Found only the Pack index cache: `C:\Keil_v5\ARM\PACK\.Web\Keil.STM32H7xx_DFP.pdsc`
  - No installed `STM32H7xx_DFP` pack contents were found under `C:\Keil_v5\ARM\PACK\...`
  - No local H750 `.FLM` file was found in the installed Pack tree
- The cached `.pdsc` does show the algorithms that Keil would use if the pack were installed:
  - internal flash: `CMSIS/Flash/STM32H7x_2048.FLM`
  - several board-specific external QSPI algorithms such as `STM32H7xx_MT25TL01G.FLM`

## Recommended Next Changes

1. Implement a real CMSIS-DAP packet ring:
   - allocate 8 request buffers and 8 response buffers in DMA-capable internal RAM
   - keep the DAP OUT endpoint armed whenever a free request slot exists
   - process queued requests in order
   - submit IN responses as soon as each response is ready
2. If TinyUSB cannot keep multiple transfers on one OUT endpoint active, keep at least one OUT transfer armed immediately after copying the completed packet into a queue slot, instead of waiting for IN completion.
3. Add instrumentation GPIO pulses for:
   - OUT completion
   - DAP processing start/end
   - IN submit
   - IN completion
   This will separate host/OpenOCD gaps from firmware processing gaps.
4. Benchmark valid H750 SRAM windows before QSPI:
   - DTCM `0x20000000`
   - AXI SRAM banks in smaller segments
   - avoid assuming `0x24000000` is usable as one contiguous 1 MB OpenOCD region until verified.
5. After the packet queue is real, re-run:
   - 128 KB DTCM baseline
   - segmented 1 MB SRAM test
   - 16 MB QSPI memory-mapped readback

## Files and Results

- Test result: `skill/swd_dtc_probe_check.json`
- Failed 1 MB AXI SRAM probe: `skill/swd_1mb_probe_check.json`
- Key source locations:
  - `code/hbprobe/main/main.c`
  - `code/hbprobe/main/hbprobe_dap.c`
  - `code/hbprobe/main/cmsis_dap/DAP_config.h`
