# AT32F405资料下载与严重Bug排查报告

生成日期：2026-06-05

## 下载结果

已从雅特力官网资源索引下载AT32F405相关资料：

- 官方资源索引：`https://www.arterychip.com/json/Document.json`
- 本地资料目录：`downloads/AT32F405/official_materials/`
- DAPLink关键资料清单：`downloads/AT32F405/download_manifest.md`
- AT32F405产品专属全量清单：`downloads/AT32F405/download_manifest_at32f405_product_specific.md`
- DAPLink关键资料：42个文档条目，88个附件，约869 MB
- AT32F405产品专属资料：50个文档条目，108个附件；其中1个英文IAR调试FAQ链接官方返回404，中文版本已下载，且不影响DAPLink硬件功能评估

重点资料版本：

| 类型 | 文件 | 版本/日期 |
| --- | --- | --- |
| Datasheet | `DS_AT32F405_402_V2.03_EN.pdf`, `DS_AT32F405_402_V2.03_CH.pdf` | V2.03 / 2025-09-05 |
| Reference Manual | `RM_AT32F402_405_EN_V2.02.pdf`, `RM_AT32F402_405_CH_V2.02.pdf` | V2.02 / 2025-06-02 |
| Errata | `ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`, `..._CH.pdf` | V2.0.5 / 2025-10-21 |
| BSP | `AT32F402_405_Firmware_Library_V2.1.4.zip`, `AT32F402_405_Firmware_Library_V2.1.5.zip` | V2.1.4/V2.1.5 |
| 封装/原理图库 | `AT32F405_SCH_PCB_Lib_V1.1.zip` | V1.1 / 2025-10-31 |
| QSPI | `AN0088_AT32_MCU_QSPI_Application_Note_V2.0.6_EN.pdf` | V2.0.6 / 2025-02-28 |
| SPI/I2S | `AN0102_AT32_MCU_SPI_I2S_Application_Note_V2.0.2_EN.pdf` | V2.0.2 / 2024-08-28 |
| OTGHS | `AN0185_AT32_MCU_OTGHS_Application_Note_EN_V2.0.0.pdf` | V2.0.0 / 2023-06-25 |
| TinyUSB | `AN0254_TinyUSB_On_AT32_Application_Note_V2.0.2_EN.pdf` | V2.0.2 / 2025-06-30 |
| USB Bridge | `AN0212_AT32_USB_Multi_Bridge_V2.0.1_EN.pdf` | V2.0.1 / 2024-08-20 |

## 总体结论

**未发现会直接否定AT32F405RCT7-7用于DAPLink V2的致命硅片bug。**

但存在几类必须在硬件/固件设计中规避的高风险点：

- QSPI XIP/Cache限制会影响备用XIP和user data area设计。
- OTGHS PHY默认状态会带来高功耗，低功耗唤醒也有race condition。
- SPI半双工可支持SWDIO，但单个SPI无法同时硬件移位JTAG的TDI和TMS两路独立数据；这是实现架构限制，不是硅片bug。
- 高速216 MHz运行时访问部分CRM寄存器有限制，初始化顺序必须控制。
- PC13、PA11/PA12存在GPIO特殊限制，不能作为关键输出或模拟/浮空关键输入。

## 严重风险清单

### 1. QSPI XIP read mode D可能导致CS空闲仍保持低电平

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.4.3。

影响：

- 如果QSPI连接的是SRAM/PSRAM类需要刷新或依赖CS释放的器件，CS空闲仍低可能导致数据错误。
- 对DAPLink当前需求中的“备用XIP及user data area”影响较高，尤其是如果后续把QSPI用于SPI RAM/PSRAM，而不仅是NOR Flash。

规避：

- XIP读模式使用mode T。
- 如果必须使用mode D，`XIPR_DCNT`配置为小于或等于`0x10`。
- 首版建议QSPI外扩优先选NOR Flash，不建议把QSPI SRAM作为关键运行RAM。

风险等级：**高**。

### 2. QSPI Cache仅适用于XIP Read

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.4.4。

影响：

- QSPI Cache是XIP增强功能，官方限制条件是仅用于XIP Read/外部Flash扩展。
- 如果同一颗外部Flash既用于XIP代码又用于user data写入，可能出现读缓存与写入数据一致性问题，或在不满足限制条件时出现异常。

规避：

- XIP代码区和user data区逻辑隔离。
- 对user data写/擦除使用command port，不在XIP映射执行期间直接修改同一区域。
- 写入后执行必要的cache bypass/失效策略；最保守做法是写数据期间禁止从QSPI XIP执行，写完后复位或重新初始化XIP。

风险等级：**高**。

### 3. QSPI command port DMA P2M读有对齐限制

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.4.1。

影响：

- QSPI command port用DMA从外设到内存读取时，`MSIZE`必须选择word，数据长度必须是4的倍数。
- 若DAPLink把user data area做成任意长度块读写，未对齐的DMA读可能失败或数据异常。

规避：

- QSPI DMA读统一按4字节对齐和4字节长度处理。
- 非4字节尾部改用CPU polling读取，或读放大到4字节后在软件中裁剪。

风险等级：**中-高**。

### 4. QSPI command port读完成后会多发dummy clock

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.4.2。

影响：

- 官方说明多数应用无影响。
- 对常见QSPI NOR Flash通常不是阻塞问题；但如果挂接特殊器件，应验证多余dummy clock不会改变器件状态机。

规避：

- 外部存储首选常见NOR Flash。
- 若选用PSRAM/SRAM/NAND或非标准器件，必须用逻辑分析仪验证读末尾时序。

风险等级：**中**。

### 5. OTGHS PHY默认不在省电状态，可能额外消耗约35 mA

来源：`FAQ0148_AT32F405_OTGHS_PHY_Higher_Power_Consumption_EN_V2.0.0.pdf`。

影响：

- 当`OTGHS1_R`接12 kΩ参考电阻但OTGHS PHY未初始化时，官方FAQ说明功耗可能比正常高约35 mA。
- DAPLink一定使用USB HS，因此这是固件初始化时序问题，不是功能阻塞问题。

规避：

- 上电后尽早初始化OTGHS。
- 如果某个固件分支不使用OTGHS，调用BSP中的`reduce_power_consumption()`进入低功耗PHY状态。
- 量产固件必须检查USB初始化失败路径，不能让PHY长期处于未初始化高功耗状态。

风险等级：**高，偏功耗/热设计风险**。

### 6. OTGHS进入Deepsleep期间拔线可能导致无法由OTGHS唤醒

来源：`FAQ0147_How_to_wake_up_Deepsleep_in_OTGHS_mode_EN_V2.00.pdf`，也被Errata低功耗章节覆盖。

影响：

- 在USB suspend到进入Deepsleep之间，如果USB线被拔出/抖动，可能导致`OTGHS_WKUP`无法唤醒，同时功耗异常。
- DAPLink调试器通常应保持USB在线工作，不建议运行中进入Deepsleep。

规避：

- DAPLink正常连接USB期间禁用Deepsleep。
- 如必须支持USB suspend低功耗，按FAQ0147在关中断后检查PHY suspend flag和device suspend状态，再进入Deepsleep。

风险等级：**中-高，取决于是否做USB suspend低功耗**。

### 7. 单个SPI2无法同时硬件生成JTAG TDI与TMS两路独立移位数据

来源：SPI应用笔记和引脚复用检查；不是Errata硅片bug。

确认点：

- `AN0102_AT32_MCU_SPI_I2S_Application_Note_V2.0.2_EN.pdf`说明SPI主机半双工时通过MOSI收发数据，因此`PC1 / SPI2_MOSI`可作为SWDIO半双工数据脚。
- 当前pin方案中`PC3 / SPI2_MOSI`用于JTAG TDI，`PC1 / SPI2_MOSI`用于SWDIO/TMS。两者是同一个SPI2外设的两个可选MOSI复用脚，不能同时作为两路独立硬件MOSI输出。

影响：

- SWD高速数据阶段：可用`PB10/SPI2_SCK + PC1/SPI2_MOSI half-duplex`实现，风险低。
- JTAG长DR/IR scan：可用SPI输出TDI，TMS大部分时间保持GPIO常量，末尾状态切换少量bit用GPIO/bitbang处理，功能可实现但速度会下降。
- 如果要求每个JTAG TCK周期里TDI和TMS都按任意bitstream同步高速变化，单SPI2方案无法满足。

规避：

- 接受“JTAG bulk shift用SPI、TMS状态机bit用GPIO”的实现模型。
- 若要求全硬件高速JTAG，增加外部移位逻辑/小CPLD，或设计第二同步数据通道。

风险等级：**高，实现架构风险；不属于芯片验证bug**。

### 8. AHB超过120 MHz时访问CRM_BPDC/CRM_CTRLSTS寄存器有限制

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.3.1。

影响：

- AT32F405主频最高216 MHz，若在高速运行后访问这些寄存器可能不生效。
- 主要影响ERTC/复位状态/备份域相关流程，不直接影响DAPLink核心USB/SWD功能。

规避：

- 在系统升频到216 MHz前完成相关寄存器访问。
- 如运行中必须访问，先把AHB降到120 MHz或以下。

风险等级：**中**。

### 9. HICK被强制关闭再打开时稳定标志可能提前置位

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.3.2。

影响：

- 若固件强制关闭HICK，再立即依赖`HICKSTBL`切换时钟，可能出现时钟不稳定。

规避：

- 不强制关闭复位后默认开启的HICK。
- 如必须重新开启HICK，在`HICKSTBL`后额外等待10 us。

风险等级：**中**。

### 10. PC13慢上电时可能长时间Hi-Z，PA11/PA12浮空/模拟模式会偏向VDD

来源：`ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`，1.5.1和1.5.2。

影响：

- PC13不适合做关键控制输出或关键启动输入。
- PA11/PA12若作为浮空输入/模拟输入，可能接近VDD并额外消耗电流；如果后续用作OTGFS备用D-/D+，板级也要注意默认状态。

规避：

- PC13仅作非关键按键输入或不用；不要驱动LED。
- PA11/PA12不用时加不大于200 kΩ下拉，或配置为明确状态。

风险等级：**中**。

## 对DAPLink功能逐项影响

| 功能 | 是否受严重bug阻断 | 结论 |
| --- | --- | --- |
| USB HS DAPLink通信 | 否 | 功能可实现；必须12 MHz HEXT，尽早初始化OTGHS PHY，正常工作时不要进Deepsleep |
| SWD高速时序 | 否 | SPI主机半双工走MOSI，`PC1/SPI2_MOSI`方案可行 |
| JTAG全功能 | 不阻断，但有架构风险 | 单SPI无法同时硬件输出TDI和TMS；可用SPI加GPIO混合，若要全硬件高速需外部逻辑 |
| QSPI XIP | 不阻断，但风险高 | 避免XIP read mode D或限制DCNT；Cache仅用于XIP Read |
| QSPI user data area | 不阻断，但需约束 | DMA读4字节对齐；写/擦期间避免XIP同区执行和Cache一致性问题 |
| USART日志/虚拟串口 | 否 | 未发现AT32F402/405相关严重Errata |
| I2C调试辅助 | 否 | 已下载AT32F402/405 I2C应用笔记，Errata未列I2C硬件限制 |
| ADC电压/电流采样 | 否 | 未发现阻断性Errata；按ADC精度应用笔记做前端阻抗、采样时间和校准 |
| LED/GPIO | 否 | 避开PC13驱动LED；LED继续用PC6/PC7 |
| MCU自身SWD烧录 | 否 | PA13/PA14默认SWD功能可用，未发现相关Errata |

## 建议动作

1. 保留AT32F405RCT7-7作为主选，不因当前Errata否决。
2. 固件架构中明确区分SWD和JTAG加速路径：SWD可重点用SPI半双工；JTAG不要承诺全bit硬件SPI同步TMS/TDI，除非增加外部逻辑。
3. QSPI外扩首版优先使用NOR Flash；XIP只读代码区和user data写入区隔离。
4. USB HS初始化放在系统启动早期；USB连接期间不进入Deepsleep。
5. 更新原选型报告中依据的数据手册版本：本次下载到官网最新版为V2.03，早前本地`doc/at32f405.pdf`为V2.02。
