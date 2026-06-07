# HB Probe Node FPGA LA前端与数据面方案评估

日期：2026-06-07

## 结论

产品暂定名为 **HB Probe Node**，简称 **HBPN**。若基础版ESP32-P4直采无法满足协议前端、同步采样或压缩需求，可以增加Lattice FPGA作为LA前端。不建议优先采用高云或其它供应/工具链稳定性不足的国产FPGA。

推荐分层：

- **HB Probe Node / HBPN**：ESP32-P4 PARLIO直采，14路普通LA + 2路高速比较器协议输入。
- **HBPN+**：ESP32-P4 + Lattice iCE40 2K~3K级FPGA，不外挂PSRAM；FPGA只做LA前端、同步采样、浅FIFO、overflow和基础word RLE，压缩增强、USB和PC协议仍由P4负责。
- **HBPN Pro**：考虑USB 3.0数据面，使用更强FPGA或专用USB 3.0 FIFO/控制器，面向更高采样率、深缓存和更强协议分析。

当前最值得预研的数据面不是SDIO，而是：

```text
Lattice FPGA
  -> QSPI/OSPI slave FIFO
  -> ESP32-P4 GP-SPI3 master DMA
  -> USB HS bulk
  -> PC
```

原因是GP-SPI支持Q/O多线模式，master最高速率资料口径可到80 MHz，内部数据面带宽已经接近或超过USB 2.0 HS实际可持续吞吐；同时FPGA侧实现自定义SPI/QSPI slave FIFO比实现完整SDIO slave更简单。

## HBPN产品分层

| 版本 | 暂定定位 | 主控/前端 | 数据面 | 存储 | 目标 |
| --- | --- | --- | --- | --- | --- |
| HBPN | 基础版 | ESP32-P4直采 + 2ch高速比较器 | P4 PARLIO / USB HS | P4内部RAM/PSRAM | 低成本CMSIS-DAP + 常见LA + DP AUX/USB-PD辅助输入 |
| HBPN+ | 中配版 | ESP32-P4 + iCE40 2K~3K | GP-SPI3 QSPI slave FIFO优先，PARLIO备选 | 不外挂PSRAM，仅用FPGA内部RAM/FIFO | LA前端同步采样 + 基础RLE，降低P4采样压力 |
| HBPN Pro | 高配版 | 更强FPGA或USB 3.0桥接芯片 | USB 3.0优先 | 可选大容量RAM | 更高采样率/更大缓存/更强协议分析 |

## HBPN+方案固定约束

HBPN+当前约束如下：

```text
MCU:
  ESP32-P4

FPGA:
  Lattice iCE40 2K~3K级别
  不使用高云或其它供应/工具链稳定性不足的国产FPGA

外部RAM:
  不外挂PSRAM/SDRAM/DDR
  仅使用FPGA内部BRAM/SPRAM作为浅FIFO和packet buffer

FPGA职责:
  LA输入同步采样
  简单edge/mask trigger
  word-level RLE
  raw fallback
  shallow FIFO
  overflow/fail flag
  QSPI/并口数据输出到P4

P4职责:
  接收FPGA packet stream
  USB HS vendor bulk
  复杂per-channel压缩/协议封装
  PC控制协议
  DAP/bridge复合设备
```

HBPN+不把FPGA定位为完整LA处理器。FPGA只做P4直接IO不擅长的部分：前端同步采样、最基础RLE和确定性overflow。复杂自适应压缩、协议解析和USB上传继续放在P4/PC侧。

### HBPN+ FPGA资源预估

以iCE40 LUT4为参考，`QSPI slave + word RLE`的大致资源：

| 模块 | 估算LUT4 |
| --- | ---: |
| QSPI slave PHY / shift / command parser | 300~800 |
| register bank / control/status | 100~300 |
| 16ch sampler / channel mask | 100~250 |
| word RLE comparator / run counter | 150~400 |
| packet/header generator | 200~500 |
| FIFO control / pointers / CDC | 300~800 |
| overflow / simple trigger / state machine | 100~300 |
| 调试余量 | 100~300 |

预估：

```text
最小可用版:
  800~1500 LUT4

工程可用版:
  1500~2500 LUT4

带更完整packet/FIFO/统计:
  2500~4000 LUT4
```

因此HBPN+应选择iCE40 2K~3K级别作为最低目标，但需要严格控制功能边界。若要加入per-channel adaptive压缩、edge/event编码、外部PSRAM controller、SDIO slave或复杂协议触发，应升级到更大FPGA，不应继续压在HBPN+上。

### HBPN+不外挂PSRAM的原因

此前评估过iCE40外挂QSPI PSRAM。结论是：8 MB QSPI PSRAM最具性价比，32 MB才接近DSLogic Plus的256 Mbit缓存容量，但iCE40 + QSPI PSRAM瓶颈主要在写入带宽和控制器复杂度，不在容量。

HBPN+暂不外挂PSRAM，理由：

- 保持BOM、PCB和FPGA逻辑简单。
- 避免把iCE40资源消耗在PSRAM controller和仲裁上。
- 避免给用户造成“可媲美DSLogic Plus深缓存”的误导。
- 让FPGA只负责低风险、确定性的前端同步采样和RLE。

HBPN+不承诺：

```text
16ch高速raw深缓存
DSLogic Plus级400 MHz timing
DSLogic Pro级深缓存/USB3性能
```

HBPN+可争取：

```text
16ch中低速同步LA
8ch较高速stream/buffer
空闲/低活动总线word RLE压缩
确定性overflow/fail
P4 USB HS实时上传
```

### HBPN+ RLE策略

HBPN+ FPGA只做word-level RLE：

```text
if sample == last_sample:
  run_count++
else:
  emit(last_sample, run_count)
  last_sample = sample
  run_count = 1
```

原因：

- LUT成本低。
- 对总线空闲、GPIO、电源时序、低活动协议非常有效。
- 可显著降低P4和USB压力。
- 遇到SPI SCK、高频PWM、随机并行总线等高活动信号时可自动退回raw packet。

不在HBPN+ FPGA中实现：

- per-channel adaptive压缩。
- edge/event variable-length编码。
- clock-aware SPI SCK专用压缩。
- 协议级触发。

这些功能保留给P4/PC，或留到HBPN Pro。

## 候选FPGA路线

| 路线 | 适合定位 | 优点 | 限制 |
| --- | --- | --- | --- |
| Lattice iCE40 2K~3K / UltraPlus | HBPN+前端 | 低功耗、生态成熟、适合同步采样/浅FIFO/word RLE | 不外挂PSRAM时只能做浅缓存；复杂压缩和SDIO slave不放入HBPN+ |
| Lattice MachXO2/3/5-NX | 控制/桥接/简单采样 | 非易失、启动快、适合glue logic和简单FIFO | 压缩和大缓存能力取决于具体型号 |
| Lattice ECP5 | 高配LA前端 | 资源、PLL、BRAM和外部存储能力更强 | BOM、封装、电源和PCB复杂度更高 |
| AMD/Xilinx Spartan-7 | 高配稳定路线 | 工具链和器件能力强，适合复杂前端 | 成本、供电和配置复杂度较高 |

## FPGA与P4的职责分工

HBPN+优先方案：

```text
FPGA:
  - 16ch同步采样
  - 简单edge/mask trigger
  - 浅FIFO和overflow检测
  - word-level RLE
  - raw fallback
  - QSPI/OSPI slave FIFO或并口FIFO输出

ESP32-P4:
  - GP-SPI3或PARLIO DMA接收
  - blockize
  - per-channel adaptive compression
  - USB HS vendor bulk stream
  - PC协议、控制面、错误上报
```

这种分工降低FPGA资源压力。P4仍负责可迭代的复杂压缩算法和USB协议，FPGA只保证前端同步采样、基础RLE和数据入口稳定。

## 数据面比较

### GP-SPI3 QSPI/OSPI slave FIFO

推荐优先验证。

带宽估算：

```text
1-bit SPI  @ 80 MHz = 10 MB/s
4-bit QSPI @ 80 MHz = 40 MB/s
8-bit OSPI @ 80 MHz = 80 MB/s
```

价值：

- QSPI 40 MB/s已经接近或超过P4 USB HS实际可持续吞吐目标。
- OSPI 80 MB/s可作为内部burst链路，但长期stream仍受USB HS限制。
- FPGA侧协议可自定义为简单FIFO读，不需要完整SDIO card state machine。
- 引脚数低于16-bit PARLIO，并保留LA外部连接灵活性。

建议协议：

```text
P4 asserts CS
P4 sends READ_FIFO command
FPGA returns packet stream on IO[3:0] or IO[7:0]
FPGA_IRQ indicates FIFO data available
FPGA_OVERFLOW indicates capture failed
```

风险：

- 需确认ESP32-P4 GP-SPI3的Q/O模式能用于普通外设DMA读，而不是只服务flash/psram路径。
- 80 MHz QSPI/OSPI对PCB走线、FPGA时序和采样相位有要求。
- 同一GP-SPI3若还承担USB-SPI bridge，需要工作模式互斥或片选/复用规划。

### PARLIO并口FIFO

风险最低，适合首个硬件验证。

```text
FPGA DATA[7:0]或DATA[15:0]
FPGA STB/VALID/OVERFLOW
P4 PARLIO RX + GDMA
```

优点：

- source-synchronous，协议简单。
- FPGA实现成本低。
- 适合快速验证采样、FIFO、USB stream和overflow策略。

缺点：

- 占用P4引脚多。
- 16-bit PARLIO虽然带宽高，但USB HS仍是最终出口。

### SDIO slave

不作为首选。

优点：

- 引脚少。
- 4-bit 25/50 MHz理论带宽约12.5/25 MB/s。

缺点：

- FPGA侧需要实现CMD state machine、CRC7/CRC16、block transfer、初始化和时钟域处理。
- P4 driver兼容和调试成本高于自定义QSPI FIFO。
- 带宽未必优于QSPI，复杂度却更高。

## 外部RAM缓存评估

iCE40系列可以外接RAM，但HBPN+当前明确不外挂PSRAM。以下内容仅作为Pro或后续扩展评估。

可选RAM：

- QSPI/OPI PSRAM：容量大、引脚少，适合压缩后缓存、短窗口缓存和USB/P4抖动吸收。
- QSPI SRAM：延迟稳定但容量较小，适合FIFO。
- Parallel SRAM：时序简单但引脚多，不适合小封装低成本方案。
- SDRAM/DDR：理论可行，但不建议iCE40优先；若需要深缓存，ECP5/Spartan-7更合适。

带宽压力：

```text
16ch @ 100 MSa/s raw = 200 MB/s
16ch @ 40 MSa/s raw  = 80 MB/s
8ch  @ 40 MSa/s raw  = 40 MB/s
```

普通QSPI PSRAM很难长期承受80~200 MB/s raw写入。因此iCE40外部RAM应定位为：

- 压缩后数据缓存。
- 短burst raw缓存。
- pre/post trigger短窗口。
- P4/USB传输抖动吸收FIFO。

不应定位为专业LA高速raw深存储。若产品目标需要深缓存，应进入HBPN Pro路线，而不是继续堆叠HBPN+。

## 可突破的基础版限制

HBPN+的Lattice FPGA前端可以突破：

- P4 PARLIO直接采样的40 MSa/s上限。
- P4多通道同步采样和特殊阈值前端不足。
- P4实时触发/预处理压力。
- P4对DP AUX、USB-PD CC等特殊输入的前端限制。
- 基础word RLE下沉到FPGA，降低P4负担。

不能突破：

- USB 2.0 HS最终出口吞吐。
- 高熵高速数据不可压缩。
- P4 vendor bulk实际吞吐未知。
- iCE40 2K~3K资源有限，无法承诺完整高配协议分析仪能力。
- 不外挂PSRAM，无法承诺深缓存raw capture。

## 建议验证顺序

1. 验证P4 USB HS vendor bulk benchmark，确认10/20/30 MB/s持续吞吐边界。
2. 用iCE40 2K~3K实现最小并口FIFO到P4 PARLIO，验证LA前端、P4接收和USB stream。
3. 在iCE40中加入word-level RLE和raw fallback，测压缩收益与overflow行为。
4. 实现GP-SPI3 QSPI slave FIFO原型，比较其与PARLIO在吞吐、CPU占用、pin占用和稳定性上的差异。
5. 若需要深缓存、复杂压缩或USB 3.0数据面，进入HBPN Pro路线，不在HBPN+上外挂PSRAM硬撑。

## 当前推荐

HBPN短期样机：

```text
基础版P4直采
  + 14ch 1.2~5 V普通LA
  + 2ch TLV3502高速比较器协议输入
```

HBPN+预研：

```text
ESP32-P4 + Lattice iCE40 2K~3K
  + 不外挂PSRAM
  + 同步采样/浅FIFO/简单trigger/word RLE
  + GP-SPI3 QSPI slave FIFO到P4
  + P4负责复杂压缩和USB
```

HBPN Pro预研：

```text
Lattice ECP5 / Spartan-7 / USB 3.0 FIFO或控制器
  + 可调阈值差分输入前端
  + FPGA触发/压缩/缓存
  + USB 3.0数据面
```
