# HBProbe SWD Dedicated GPIO Benchmark Report - 2026-06-15

## 背景

从 GitHub 拉取最新代码后，本机 ESP-IDF 6.0 环境无法直接编译另一台电脑提交的 PSRAM benchmark 代码。本轮目标是先恢复可编译、可烧录、可通过 OpenOCD 访问 H750，并继续验证最新 dedicated GPIO SWD 路径。

## 本机 IDF 差异

- 本机 `G:\esp32-s3\esp-idf\components\esp_driver_dma` 中没有 `esp_memcpy_blocking()`。
- 本机 `gdma_channel_alloc_config_t` 只有 `flags.isr_cache_safe`，没有另一台电脑代码里使用的 `intr_priority` 字段。
- 为避免破坏另一台电脑可用的 PSRAM benchmark 实现，本轮没有改写 PSRAM benchmark 的实现逻辑，只用 `HBPROBE_ENABLE_PSRAM_BENCHMARKS=0` 在本机编译路径屏蔽相关 vendor request。
- `HBPROBE_REQ_PSRAM_REG_DUMP` 仍保留，用于查看 PSRAM/flash 寄存器状态。

## 修复内容

1. `hbprobe_dap_port_setup()` 在 dedicated GPIO 模式下会先释放 dedicated bundle，再执行普通 GPIO 初始化，最后重新初始化 dedicated GPIO，并强制 SWCLK/SWDIO/nRESET 输出高电平。
   - 根因：OpenOCD 连接失败时日志显示 `nRESET = 0`，说明 DAP port setup 后 dedicated GPIO 状态与普通 GPIO reset 流程不一致。

2. dedicated GPIO 热路径加入 `g_hbprobe_dedicated_io_enabled` 全局标志和 `hbprobe_dedicated_io_fast_enabled()` inline helper。
   - `DAP_config.h` 中 SWCLK/SWDIO/nRESET 的高频访问改为 inline flag 判断，避免每 bit 调用 `hbprobe_dedicated_io_enabled()`。

3. 本机暂时屏蔽 PSRAM benchmark 编译路径。
   - 原实现仍保留在 `#if HBPROBE_ENABLE_PSRAM_BENCHMARKS` 内，后续应同步另一台电脑的 IDF 私有补丁或改成双方 IDF 都支持的 API 后再启用。

## Build / Flash

- Build: `idf.py -C code\hbprobe build` 成功。
- Flash: `idf.py -C code\hbprobe -p COM23 flash` 成功。
- 固件大小：`hbprobe.bin` 0xbd150 bytes，app partition 剩余 0x42eb0 bytes。

## 功能确认

重新烧录后：

- `swd-status`:
  - `io_mode=5`
  - `dedicated_enabled=1`
  - `dedicated_out_mask=7`
  - `dedicated_in_mask=7`
  - `dedicated_init_err=0`
- H750 DPIDR: `0x6ba02477`
- 短 RAM 测试：`0x24000000 length=0x1000`，10 MHz，verify OK。

## OpenOCD RAM Benchmark

测试地址：`0x24000000`，目标 H750 AXI SRAM。

### 修复前基线，64 KB

| SWD setting | Write MB/s | Read MB/s | Result |
| --- | ---: | ---: | --- |
| 1 MHz | 0.117 | 0.123 | OK |
| 5 MHz | 0.120 | 0.122 | OK |
| 10 MHz | 0.354 | 0.363 | OK |
| 20 MHz | 0.356 | 0.362 | OK |
| 40 MHz | 0.355 | 0.367 | OK |
| 80 MHz | 0.356 | 0.366 | OK |

### inline flag 优化后

| SWD setting | Length | Write MB/s | Read MB/s | Result |
| --- | ---: | ---: | ---: | --- |
| 10 MHz | 64 KB | 0.655 | 0.642 | OK |
| 80 MHz | 64 KB | 0.649 | 0.645 | OK |
| 10 MHz | 512 KB | 0.686 | 0.649 | OK |
| 80 MHz | 512 KB | 0.684 | 0.645 | OK |

结论：inline flag 优化后 OpenOCD 实测吞吐约提升到原来的 1.8 倍；但 10 MHz 与 80 MHz 结果几乎相同，当前瓶颈不是 SWCLK burst 的最高频率，而是 CMSIS-DAP/OpenOCD transfer 粒度、transaction 间 gap、USB/DAP 命令调度等固定开销。

## LA 波形证据

通道：

- CH8: SWDIO
- CH9: SWCLK
- CH10: SWO
- CH11: nRESET

抓波参数：

- LA: Kingst LA2016
- sample rate: 500 MHz
- threshold: 0.9 V
- trigger: CH9 rising edge
- stimulus: `python skill\benchmark_h750_ram_openocd.py 10000 --length 0x10000 --timeout 90`

文件：

- 修复前 500 MHz baseline:
  - `skill\captures\swd_dedicated_10m_64k_500m_baseline_20260615_104152.sr`
  - `skill\captures\swd_dedicated_10m_64k_500m_baseline_20260615_104152.dsl`
- inline flag 优化后:
  - `skill\captures\swd_dedicated_10m_64k_500m_inlineflag_20260615_104616.sr`
  - `skill\captures\swd_dedicated_10m_64k_500m_inlineflag_20260615_104616.dsl`

波形分析：

| Item | Baseline | inline flag 后 |
| --- | ---: | ---: |
| SWCLK burst median | 4.425 MHz | 8.621 MHz |
| SWCLK burst average | 4.358 MHz | 7.762 MHz |
| SWCLK window average | 0.874 MHz | 0.998 MHz |
| inter-burst gap median | 944 ns | 618 ns |
| inter-burst gap p95 | 151.736 us | 143.020 us |
| inter-burst gap max | 1.401 ms | 1.360 ms |
| SWDIO stable near SWCLK rising | 100.0% | 99.6% |

结论：热路径函数调用去除后，单个 burst 的有效 SWCLK 已接近 10 MHz 设置值；但窗口平均仍低于 1 MHz，说明大部分时间消耗在 burst 之间。

## Vendor SWD_Transfer Benchmark

命令：

- `python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer --clock-khz 10000 --iterations 10000 --timeout-ms 5000`
- `python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer --clock-khz 80000 --iterations 10000 --timeout-ms 5000`

结果：

- 单 transfer 理想计时约 3.9 us。
- ACK 全部为 protocol，说明该 vendor benchmark 没有执行完整 SWJ/DP 初始化，不能作为功能吞吐依据。
- 该命令后续需要补完整 line reset、JTAG-to-SWD sequence、DP abort/powerup/init，再用于脱离 OpenOCD 的固件内 SWD 极限评估。

## 当前结论

1. latest dedicated GPIO SWD 代码已经能在本机编译、烧录，并通过 OpenOCD 正常读写 H750 SRAM。
2. dedicated GPIO port setup 的 nRESET 低电平问题已经修复。
3. 热路径 inline flag 优化让 SWCLK burst median 从 4.425 MHz 提升到 8.621 MHz。
4. H750 SRAM 512 KB OpenOCD 读写约 0.65-0.69 MB/s，10 MHz 与 80 MHz 设置无明显差异。
5. 现阶段继续提升烧录/读写速度，应优先减少 CMSIS-DAP transfer 间空档，而不是继续提高单个 GPIO bit 翻转频率。

## Next Steps

1. 对照 `G:\daplink_hs\daplink` 移植 CMSIS-DAP v2 多队列/packet queue 逻辑，确认 Keil/OpenOCD 是否能提交更多 outstanding command。
2. 给 vendor `swd-bench-transfer` 补完整 SWJ/SWD 初始化，使其能稳定读 DPIDR，用于区分固件内部 SWD 极限与 OpenOCD/CMSIS-DAP host 开销。
3. 在 SWD transfer 间隙用 GPIO48/IO32 分阶段打点，测量 USB receive、DAP command parse、SWD_Transfer loop、response flush 的时间占比。
4. 继续研究 SPI 辅助模式，但必须以 33-bit read 限制为边界：32-bit data 可以走 SPI，ACK/parity/turnaround 必须保证与 ARM SWD 时序一致。
5. 等本机 IDF 同步另一台电脑补丁后，重新启用 PSRAM benchmark；或者新增兼容层，在没有 `esp_memcpy_blocking()` 和 `intr_priority` 字段时自动走标准 IDF API。
