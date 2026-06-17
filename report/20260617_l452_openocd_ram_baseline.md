# 2026-06-17 L452 OpenOCD RAM Baseline

## Scope

After fixing HBProbe nRESET handling, this step created a reproducible STM32L452 SRAM write/read benchmark through the current OpenOCD hbprobe adapter path.

This is a baseline for the normal OpenOCD MEM-AP path, not the final high-speed vendor fast queue.

## New Script

- `skill/benchmark_l452_ram_openocd.py`

Default parameters:

- OpenOCD: `G:\daplink_hs\openocd-hb\src\openocd.exe`
- Scripts: `G:\daplink_hs\openocd-hb\tcl`
- Interface: `interface\hbprobe.cfg`
- Target: `target\stm32l4x.cfg`
- Reset: `reset_config srst_only srst_nogate`
- SRAM base: `0x20000000`
- Default length: `0x8000`

The script generates a deterministic binary pattern, writes it with OpenOCD `load_image`, reads it back with `dump_image`, compares SHA-256 and reports MB/s.

Optional `--clock-init` initializes STM32L452 with HSI16 + PLL to 80MHz.  The sequence was adapted from the existing `code/RP2350` reports/source:

- `FLASH_ACR = 0x00000704`
- `RCC_PLLCFGR = 0x01000a02`
- final observed:
  - `RCC_CR = 0x03000563`
  - `RCC_CFGR = 0x0000000f`
  - `FLASH_ACR = 0x00000704`

The first 4MHz run found a script bug: repeated clock initialization tried to disable PLL while SYSCLK still used PLL.  The script now switches SYSCLK to HSI before disabling/reconfiguring PLL.

## Commands

Smoke tests:

```powershell
python skill\benchmark_l452_ram_openocd.py 2000 --length 0x1000 --timeout 60
python skill\benchmark_l452_ram_openocd.py 2000 --length 0x1000 --clock-init --timeout 60
```

Baseline tests:

```powershell
python skill\benchmark_l452_ram_openocd.py 4000 --length 0x8000 --clock-init --timeout 120
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x8000 --clock-init --timeout 120
python skill\benchmark_l452_ram_openocd.py 20000 --length 0x8000 --clock-init --timeout 120
```

## Results

| SWD clock | Length | Clock init | Result | Write MB/s | Read MB/s | Evidence |
| ---: | ---: | --- | --- | ---: | ---: | --- |
| 2MHz | 4KB | no | pass | 0.023 | 0.023 | `skill/l452_ram_rw_2000k_20260617_151326/result.json` |
| 2MHz | 4KB | yes | pass | 0.023 | 0.023 | `skill/l452_ram_rw_2000k_20260617_151335/result.json` |
| 4MHz | 32KB | yes | pass | 0.023 | 0.024 | `skill/l452_ram_rw_4000k_20260617_151359/result.json` |
| 10MHz | 32KB | yes | pass | 0.023 | 0.024 | `skill/l452_ram_rw_10000k_20260617_151410/result.json` |
| 20MHz | 32KB | yes | pass | 0.023 | 0.024 | `skill/l452_ram_rw_20000k_20260617_151416/result.json` |

Representative 20MHz log:

- `HB_L452_CLOCK rcc_cr=0x03000563 rcc_cfgr=0x0000000f pllcfgr=0x01000a02 flash_acr=0x00000704`
- `HB_RAM_WRITE_TIME 1398967 microseconds per iteration`
- `HB_RAM_READ_TIME 1391918 microseconds per iteration`
- `HBProbe SWD summary: packets=246 transfers=16858 block_packets=115`

## Interpretation

The benchmark is stable and verifies memory correctly through 20MHz, but throughput is almost independent of SWD frequency.  Therefore the current bottleneck is not SWCLK rate or L452 target clock.

OpenOCD source inspection confirms:

- `load_image` calls `target_write_buffer()`.
- Cortex-M target write/read calls `mem_ap_write_buf()` / `mem_ap_read_buf()`.
- MEM-AP queues AP `DRW` operations and calls `dap_run()`.
- The hbprobe adapter batches queued transfers and uses `DAP_TransferBlock` when command type is uniform.

The logs show block batching is active (`block_packets=115`), but the total work still involves `16858` CMSIS-DAP style SWD transfers for a 32KB write+read.  At roughly 2.8s total, the effective cost is far above raw SWD wire time.  This matches the earlier observation that generic DAP transfer handling has large per-transfer/per-packet overhead.

Conclusion: normal OpenOCD MEM-AP + CMSIS-DAP transfer batching is a correctness baseline only.  It cannot represent the final HBProbe performance target.

## Next Step For Confirmation

Proceed to an OpenOCD hbprobe vendor fast queue path:

1. Keep the normal hbprobe CMSIS-DAP path as the compatibility default.
2. Add an adapter command or auto mode for HBProbe vendor block memory access.
3. Start with L452 SRAM write-only/read-only commands at `0x20000000`.
4. Move AP `CSW/TAR` setup and final flush outside the timed high-speed burst, matching the RP2350 benchmark separation.
5. Compare against this baseline and keep result logs/waveforms for each step.
