# 2026-06-11 OpenOCD-HB Push and DAP SWD Benchmark

## OpenOCD-HB

- `G:\daplink_hs\openocd-lf` 已改名为 `G:\daplink_hs\openocd-hb`。
- 已推送到 `git@github.com:ProbeBridge/openocd-hb.git`，分支 `master` 跟踪 `origin/master`。
- 已推送提交：
  - `48a18bfd3 Add HB OpenOCD target helpers`
  - `0ef3de0b3 Zero initialize stmqspi flash bank state`
- `openocd-hb` 当前安装路径：`G:\daplink_hs\openocd-hb\install\bin\openocd.exe`。

## CW32L011 Root Files

`G:\daplink_hs` 根目录里的 `cw32l011_flash_loader.S/.bin/.o`、`openocd_cw32l011.patch`、`run_openocd_cw32l011.ps1` 没有提交。

原因：

- `.o` 是构建中间产物。
- `.ps1` 指向旧 `openocd-lf` 路径。
- patch 内容已被 `openocd-hb` 内正式提交覆盖。
- 当前 repo 内已有更合适的 CW32 loader：`contrib/loaders/flash/cw32l011_write.S/.bin`。

## Firmware Changes

- 增加 UART0 DAP profiling：vendor request `0x08`，`wValue=1/0` 开关，`wIndex` 为 packet 采样分频。
- UART0 profile baud 设为 `3000000`。实测 Windows CP210x COM23 可打开 3Mbps，但 4Mbps/5Mbps 返回参数错误。
- DAP RX/TX `esp_cache_msync()` 长度按 64B cache line 向上对齐，消除了非对齐错误路径。
- SWCLK/SWDIO/nRESET 热路径从 `gpio_ll_*` 改为 GPIO `W1TS/W1TC/IN` 直接寄存器访问。
- `SWD_TransferFast` 的 fast delay 改为空操作；实测吞吐无进一步提升。

## Profiling Findings

profile 文件：

- `skill/dap_profile_smoke_4k_uart0.log`
- `skill/dap_profile_smoke_4k_uart0_aligned.log`

关键结论：

- 修复前每个 DAP packet 的 `esp_cache_msync()` 因长度非 64B 对齐报错，固定开销约 `435-447 us`。
- 修复后 `msync_us` 降为约 `4-9 us`。
- 剩余主要耗时在 CMSIS-DAP SWD 主路径：
  - `DAP_TransferBlock` 约 126 word 时约 `6.5-6.8 ms`。
  - `DAP_Transfer` 约 128 transfer 时约 `6.9-7.0 ms`。
- USB bulk/TinyUSB 提交开销通常只有个位数 us，不是当前瓶颈。

## Benchmark Results

脚本：`skill/benchmark_swd_spi_openocd.py`

改动：

- 默认优先使用 `G:\daplink_hs\openocd-hb\install`。
- 使用 `interface/daplink-bulk.cfg`。
- 单个 OpenOCD 会话内完成 write/read，避免 reset 后 SRAM 被目标程序改写。
- 使用 OpenOCD Tcl `time` 只统计 `load_image`/`dump_image`，不把 OpenOCD 启动时间算进吞吐。
- 增加 `--profile-div`，异常退出也会关闭固件 profiling。

64KB SRAM write/read，地址 `0x24000000`：

| firmware state | best adapter setting | write MB/s | read MB/s | verify |
| --- | ---: | ---: | ---: | --- |
| cache aligned only | 12MHz+ | 0.0906 | 0.0892 | OK |
| direct GPIO | 12MHz+ | 0.1023 | 0.1017 | OK |
| direct GPIO + empty fast delay | 12MHz+ | 0.1023 | 0.1004 | OK |

256KB best single point:

- file: `skill/swd_spi_rw_benchmark_best_256k.json`
- adapter setting: `12000 kHz`
- write: `0.1021 MB/s`
- read: `0.1002 MB/s`
- verify: OK

SPI sequence accelerator:

- `--spi-accel on --spi-khz 80000` 与 off 基本一致。
- 原因：OpenOCD SRAM load/dump 主路径走 CMSIS-DAP `DAP_Transfer` / `DAP_TransferBlock`，不是 `SWJ_Sequence`；当前 SPI accelerator 只覆盖短 sequence 输出。

## Logic Analyzer

通道：

- `CH8 = SWDIO`
- `CH9 = SWCLK`
- `CH10 = SWO`
- `CH11 = NRST`

波形文件：

- `skill/swd_swclk_12mhz_1ms_20260611.sr`
- `skill/swd_swclk_12mhz_1ms_20260611.dsl`
- `skill/swd_swclk_directgpio_12mhz_20260611.sr`
- `skill/swd_swclk_directgpio_12mhz_20260611.dsl`

结论：

- OpenOCD 显示 `clock speed 12000 kHz` 是请求值，不代表 P4 实际物理 SWCLK。
- 修复前 CH9 实测平均约 `1.07 MHz`。
- 直接 GPIO 后 CH9 实测平均约 `1.21 MHz`。
- 所以当前 SWD 读写上限由 P4 GPIO bitbang SWD transfer 主路径限制。

## Next Optimization Direction

当前已经确认 USB bulk 和 OpenOCD bulk backend 不是主要瓶颈。继续提升 SWD 烧录/校验速度需要优化 `DAP_Transfer`/`DAP_TransferBlock`：

- 对 write transfer：用 SPI 批量输出 request 和 data phase，中间保留 GPIO 读 ack。
- 对 read transfer：需要研究 SPI/RMT/GDMA 输入采样，至少批量化 32-bit data phase；否则读速会被逐 bit GPIO 采样限制。
- 更激进方案是实现专用 SWD transaction engine，避免 CMSIS-DAP 参考实现每个 transfer 的大量函数/分支/方向切换开销。
