# 2026-06-16 H750 480MHz SWD Benchmark

## Scope

本轮目标是确认 SWD benchmark 前 target STM32H750 已被配置到 480MHz，并用波形证据解释当前 OpenOCD RAM 写读吞吐没有随 `adapter speed` 提升的原因。

频率基准：

- target STM32H750: `SYSCLK=480MHz`, `HCLK=240MHz`。
- ESP32-P4: CPU / cycle counter / dedicated GPIO benchmark 按 `360MHz` 处理。
- ESP32-P4 GP-SPI 外设时钟源可来自更高频时钟，不等同于 P4 CPU 频率。

## Code Changes

- `skill/benchmark_h750_ram_openocd.py`
  - 默认在 RAM 写读测试前执行 `--h750-clock-init direct-480`。
  - 直接通过 OpenOCD `mww/mdw` 配置并回读 H750 RCC/PWR/FLASH/SYSCFG 寄存器。
  - HSE 按 25MHz，PLL1 配置为 `M=5, N=192, P=2, Q=15, R=2`，`SYSCLK=PLL1P=480MHz`。
  - 结果 JSON 新增 `h750_clock_init` 和 `h750_clock_summary`。
- `skill/check_h750_clock_openocd.py`
  - 增加 `PWR_CR3`, `RCC_APB4ENR`, `SYSCFG_PWRCR` 解码，用于确认 LDO、SYSCFG clock、overdrive。
- `code/hbprobe/main/hbprobe_dap.c/.h` 和 `code/hbprobe/tools/hbprobe_bulk.py`
  - 修正 P4 GP-SPI clock plan，使 direct-register fast path 与 IDF 的 source pre-divider 约束一致。
  - `swd-status` 额外输出 GP-SPI2/3 clock source/divider/raw clock register，便于核对名义频率和寄存器状态。

## Validation

固件已重新 build 并烧录到 `COM23`：

```text
idf.py -C code\hbprobe build
idf.py -C code\hbprobe -p COM23 flash
```

build/flash 均成功，`hbprobe.bin` 大小 `0x93aa0`，app 分区剩余约 42%。

短回归测试：

```text
python skill\benchmark_h750_ram_openocd.py 10000 --length 0x1000 --timeout 60 --work-dir skill\h750_ram_rw_10000k_after_final_flash_20260616
```

结果：

- `DPIDR=0x6ba02477`
- `SYSCLK=480.0MHz`, `HCLK=240.0MHz`
- `vos=3`, `vos_ready=True`, `ldo=True`, `overdrive=True`
- write `0.336 MB/s`, read `0.651 MB/s`
- `verify_ok=True`

512KB RAM benchmark:

| Requested SWD | OpenOCD actual | H750 clock | Write | Read | Verify |
| --- | --- | --- | --- | --- | --- |
| 40MHz | 40MHz | SYSCLK 480MHz / HCLK 240MHz | 0.701 MB/s | 0.722 MB/s | OK |
| 80MHz | 80MHz | SYSCLK 480MHz / HCLK 240MHz | 0.702 MB/s | 0.720 MB/s | OK |

结论：target clock 已不是当前吞吐瓶颈。`adapter speed 40MHz` 到 `80MHz` 吞吐几乎不变。

## Waveform Evidence

80MHz 请求下抓波文件：

- `skill/captures/swd_openocd_80m_clockinit_4k_20260616_175902.sr`
- `skill/captures/swd_openocd_80m_clockinit_4k_20260616_175902.dsl`
- `skill/captures/swd_openocd_80m_clockinit_4k_20260616_175902.swd.txt`

解码结果包含有效 SWD 包：

- `IDCODE` read OK, data `0x6ba02477`
- `CTRL/STAT` read data `0xf8000040`

边沿统计：

- CH9/SWCLK edges: `1376`
- burst median frequency: about `8.93MHz`
- burst average frequency: about `8.57MHz`
- inter-burst gap count: `12`
- inter-burst gap max: about `276us`

OpenOCD 已接受并打印 `clock speed 80000 kHz`，但外部物理 SWCLK burst 仍约 `8.9MHz`。这解释了 40/80MHz RAM benchmark 吞吐相同。

## Root Cause

当前剩余瓶颈不是 H750 主频，而是 P4 端 SWD fast path 的实际物理时序没有达到 host 请求频率。

已验证的失败实验：

- 将 SWD delay 表直接改成全 0 会进入 unthrottled no-delay path。
- 该路径不再按 host 请求频率限速，10MHz/20MHz/40MHz 下连接不稳定或失败。
- 因此不能简单用“全 0 delay”作为默认优化。

更合理的修复方向：

1. 保留原生 DAPLink/CMSIS-DAP 兼容路径。
2. 增加可校准的 dedicated GPIO batch transfer path，而不是二值化 slow/no-delay。
3. 以 P4 `360MHz` cycle counter 为基准，对 request/ACK/read-data/write-data/parity/idle 分段校准。
4. 用 LA 验证 OpenOCD 设置频率与最终 SWCLK 频率一致，优先保证 10MHz、20MHz、40MHz 的物理频率准确。
5. SPI assist 继续作为 vendor/test mode 推进，确认稳定后再并入原生 DAPLink 业务。

## Notes

- `py_compile` 在本机因 `skill\__pycache__` 权限被拒绝，已改用无写入的 AST parse 验证脚本语法。
- 非提权 sigrok 抓波遇到 `LIBUSB_ERROR_ACCESS`，提权后抓波成功。
- 本轮没有修改 PSRAM benchmark 实现方式。
