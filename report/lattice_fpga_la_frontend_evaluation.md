# Lattice FPGA LA前端与P4数据面方案评估

日期：2026-06-07

## 结论

若基础版ESP32-P4直采无法满足协议前端、同步采样或压缩需求，可以增加Lattice FPGA作为LA前端。不建议优先采用高云或其它供应/工具链稳定性不足的国产FPGA。

推荐分层：

- 基础版：ESP32-P4 PARLIO直采，14路普通LA + 2路高速比较器协议输入。
- 中配版：Lattice iCE40/MachXO负责LA同步采样、简单触发、浅FIFO，压缩主要放在P4。
- 高配版：Lattice ECP5或AMD/Xilinx Spartan-7负责宽电压可调阈值前端、同步采样、触发、压缩和较深缓存。

当前最值得预研的数据面不是SDIO，而是：

```text
Lattice FPGA
  -> QSPI/OSPI slave FIFO
  -> ESP32-P4 GP-SPI3 master DMA
  -> USB HS bulk
  -> PC
```

原因是GP-SPI支持Q/O多线模式，master最高速率资料口径可到80 MHz，内部数据面带宽已经接近或超过USB 2.0 HS实际可持续吞吐；同时FPGA侧实现自定义SPI/QSPI slave FIFO比实现完整SDIO slave更简单。

## 候选FPGA路线

| 路线 | 适合定位 | 优点 | 限制 |
| --- | --- | --- | --- |
| Lattice iCE40 UltraPlus | 低成本中配前端 | 低功耗、生态成熟、适合同步采样/浅FIFO/简单触发 | 资源较小，复杂SDIO slave、深压缩和高速外部RAM控制会吃紧 |
| Lattice MachXO2/3/5-NX | 控制/桥接/简单采样 | 非易失、启动快、适合glue logic和简单FIFO | 压缩和大缓存能力取决于具体型号 |
| Lattice ECP5 | 高配LA前端 | 资源、PLL、BRAM和外部存储能力更强 | BOM、封装、电源和PCB复杂度更高 |
| AMD/Xilinx Spartan-7 | 高配稳定路线 | 工具链和器件能力强，适合复杂前端 | 成本、供电和配置复杂度较高 |

## FPGA与P4的职责分工

中配优先方案：

```text
FPGA:
  - 16ch同步采样
  - 简单edge/mask trigger
  - 浅FIFO和overflow检测
  - 可选简单RLE/edge预处理
  - QSPI/OSPI slave FIFO或并口FIFO输出

ESP32-P4:
  - GP-SPI3或PARLIO DMA接收
  - blockize
  - per-channel adaptive compression
  - USB HS vendor bulk stream
  - PC协议、控制面、错误上报
```

这种分工降低FPGA资源压力。P4仍负责可迭代的压缩算法和USB协议，FPGA只保证前端同步采样和数据入口稳定。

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

## 外部RAM缓存

iCE40系列可以外接RAM，但不适合作为高速raw深缓存平台。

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

不应定位为专业LA高速raw深存储。

## 可突破的基础版限制

Lattice FPGA前端可以突破：

- P4 PARLIO直接采样的40 MSa/s上限。
- P4多通道同步采样和特殊阈值前端不足。
- P4实时触发/预处理压力。
- P4对DP AUX、USB-PD CC等特殊输入的前端限制。
- 未来可把部分压缩下沉到FPGA，降低P4负担。

不能突破：

- USB 2.0 HS最终出口吞吐。
- 高熵高速数据不可压缩。
- P4 vendor bulk实际吞吐未知。
- 低成本FPGA资源有限，无法承诺完整高配协议分析仪能力。

## 建议验证顺序

1. 验证P4 USB HS vendor bulk benchmark，确认10/20/30 MB/s持续吞吐边界。
2. 用Lattice FPGA实现最小并口FIFO到P4 PARLIO，验证LA前端、P4接收和USB stream。
3. 实现GP-SPI3 QSPI slave FIFO原型，比较其与PARLIO在吞吐、CPU占用、pin占用和稳定性上的差异。
4. 只在QSPI方案不满足pin或系统架构需求时，再评估SDIO slave。
5. 若需要深缓存或复杂压缩，再从iCE40/MachXO升级到ECP5或Spartan-7。

## 当前推荐

短期样机：

```text
基础版P4直采
  + 14ch 1.2~5 V普通LA
  + 2ch TLV3502高速比较器协议输入
```

中配预研：

```text
Lattice iCE40/MachXO
  + 同步采样/浅FIFO/简单trigger
  + GP-SPI3 QSPI slave FIFO到P4
  + P4负责压缩和USB
```

高配预研：

```text
Lattice ECP5或Spartan-7
  + 可调阈值差分输入前端
  + FPGA触发/压缩/缓存
  + P4或专用USB FIFO输出
```
