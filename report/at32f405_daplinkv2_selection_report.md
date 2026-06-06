# DAPLink V2 MCU选型报告

生成日期：2026-06-05

## 结论

推荐主选芯片（功能优先）：**AT32F405RCT7-7**

- 厂商：Artery / 雅特力
- 封装：LQFP64 7 x 7 mm
- Flash：256 KB，用于bootloader + app
- SRAM：96 KB + 6 KB
- 主频：216 MHz Cortex-M4F
- GPIO：53个
- USB：1路OTGHS，片上PHY，用于DAPLink USB通信
- 外扩存储：1路QSPI，可连接外部SPI Flash，用于备用XIP和user data area
- 工作电压：2.4 V至3.6 V；USB HS部分按数据手册电气特性建议3.0 V至3.6 V，板级建议使用3.3 V供电

版图约束结论：**AT32F405不能满足QSPI CS/SCK/IO0~IO3六根信号脚号完全连续**。按数据手册V2.03表9，AT32F405系列只有QFN32、LQFP48/QFN48、LQFP64等封装，没有可切换的LQFP100或更大封装；LQFP64中最接近的QSPI组合为23/24/25/26/27/29脚，中间隔着28脚PB2。因此，如果“QSPI六线必须完全连续”是硬性指标，应否决AT32F405并改选其它MCU；如果接受一脚间隔，则AT32F405RCT7-7仍是功能完整、库存较好的主选。

不推荐使用AT32F402系列，因为AT32F402没有OTGHS。若只做低成本精简版，AT32F405CCT7的LQFP48也能满足部分需求，但GPIO只有37个，且缺少PC8/PC9/PC10/PC11等64脚封装引脚，QSPI会明显挤占目标调试、UART、I2C和ADC资源，不适合“全功能”DAPLink V2。

## 依据

本报告依据本地数据手册和后续下载的官方资料：

- `doc/at32f405.pdf`
- 标题：AT32F405/402系列 数据手册
- 版本：2.02
- 日期：2025.1.17
- `downloads/AT32F405/official_materials/datasheet/DS_AT32F405_402_V2.03_EN.pdf`
- `downloads/AT32F405/official_materials/reference_manual/RM_AT32F402_405_EN_V2.02.pdf`
- `downloads/AT32F405/official_materials/appnote/ES0011_AT32F402_405_Errata_Sheet_V2.0.5_EN.pdf`
- `downloads/AT32F405/official_materials/appnote/AN0088_AT32_MCU_QSPI_Application_Note_V2.0.6_EN.pdf`
- `downloads/AT32F405/official_materials/appnote/AN0102_AT32_MCU_SPI_I2S_Application_Note_V2.0.2_EN.pdf`
- 资料下载与Errata排查报告：`report/at32f405_materials_and_errata_review.md`

关键依据：

- 表1：AT32F405 256 KB型号包括AT32F405RCT7、AT32F405RCT7-7、AT32F405CCT7、AT32F405CCU7、AT32F405KCU7-4。
- 表3：AT32F405 256 KB、QSPI 1路、I2C 3路、USART/UART最高6/2路、OTGHS 1路、OTGFS 1路、LQFP64封装有53个GPIO和16个ADC外部通道。
- 第3章图1和表9：LQFP64引脚分布及复用功能；QSPI可选脚中不存在CS/SCK/IO0/IO1/IO2/IO3六线脚号完全连续组合。
- 第4.3.6节：HEXT支持4 MHz至25 MHz无源晶体，手册给出12 MHz晶振典型应用。
- 第4.3.12节：NRST内部上拉，建议外部复位保护网络。
- 第4.3.18节：OTGHS_R外接12 kΩ +/-1%参考电阻。
- Errata V2.0.5未发现直接否定AT32F405用于DAPLink V2的致命硅片bug；需要规避QSPI XIP/Cache、OTGHS低功耗/功耗、CRM高速访问和PC13/PA11/PA12特殊限制。

## 价格参考

价格会随库存和汇率变化，以下为2026-06-04查询到的在线参考价。

| 型号 | 封装 | 来源 | 库存/状态 | 参考价 |
| --- | --- | --- | --- | --- |
| AT32F405RCT7-7 | LQFP64 7 x 7 mm | JLCPCB, C19674180 | In Stock: 267 | 1+ $2.7901；100+ $1.8225；1000+ $1.6454 |
| AT32F405RCT7 | LQFP64 10 x 10 mm | LCSC, C47090415 | 查询页显示Out of Stock，价格为Reference Only | 1+ $2.3318；160+ $1.5479；960+ $1.4034 |
| AT32F405CCT7 | LQFP48 7 x 7 mm | LCSC, C47115471 | In-Stock: 287 | 1+ $1.9706；250+ $1.2874；1000+ $1.1616 |

价格来源：

- JLCPCB AT32F405RCT7-7: https://jlcpcb.com/partdetail/ARTERY-AT32F405RCT77/C19674180
- LCSC AT32F405RCT7: https://www.lcsc.com/product-detail/C47090415.html
- LCSC AT32F405CCT7: https://www.lcsc.com/product-detail/C47115471.html

## 推荐引脚分配

目标：覆盖DAPLink V2完整功能，包括USB HS、QSPI外部Flash、目标侧SWD/JTAG、目标复位、目标UART桥、I2C调试辅助、目标电压/电流采样、LED、本芯片烧录调试口、NRST、BOOT0和12 MHz无源晶振。

### 电源、时钟、复位、启动

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 1,36,64 | VDD | 3.3 V数字电源 | 每个VDD就近放置0.1 uF去耦，另加bulk电容 |
| 31,63 | VSS | 数字地 | 连接完整地平面 |
| 13 | VDDA | 3.3 V模拟电源 | 建议由3.3 V经磁珠/RC滤波供电 |
| 12 | VSSA | 模拟地 | 与地平面单点/低阻连接 |
| 5 | PF0 / HEXT_IN | 12 MHz无源晶振输入 | USB HS和系统时钟；晶体靠近MCU |
| 6 | PF1 / HEXT_OUT | 12 MHz无源晶振输出 | CL1/CL2按晶体负载电容计算 |
| 7 | NRST | MCU_NRST | 复位按键、下载器NRST、0.1 uF到地；保留测试点 |
| 60 | PF11 / BOOT0 | BOOT0 | 外接下拉，手册建议3.3 kΩ或以下；可加跳帽/测试点进ROM Bootloader |
| 2 | PC13 | LOCAL_BOOT_BUTTON，可选 | 只作输入；手册提示PC13输出驱动能力有限，不建议驱动LED |
| 3,4 | PC14/PC15 | 预留LEXT，可选 | 如后续需要RTC可接32.768 kHz晶振；DAPLink基础功能可NC |

### USB HS通信

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 33 | OTGHS1_R | USB_HS_RREF | 外接12 kΩ +/-1%到数字地 |
| 34 | OTGHS1_D- | USB_HS_DM | 到USB连接器D-，按USB HS差分阻抗布线 |
| 35 | OTGHS1_D+ | USB_HS_DP | 到USB连接器D+，按USB HS差分阻抗布线 |
| 32 | PB13 / OTGHS1_VBUS | USB_VBUS_SENSE | 通过分压/保护检测USB VBUS |
| 30 | PB12 / OTGHS1_ID | USB_ID，可选/预留 | 固定USB device模式可NC；如用Micro-AB OTG再连接ID |

### QSPI外部Flash

该组优先选择LQFP64脚号尽量连续的一组pin，便于QSPI走线短、等长和参考地连续。数据手册V2.03表9显示，AT32F405 LQFP64没有CS/SCK/IO0/IO1/IO2/IO3六线完全连续的复用组合。当前只给出最接近连续的折中方案：IO1/IO2/IO3/IO0/SCK位于23/24/25/26/27脚，CS位于29脚，28脚PB2不走高速线，Flash建议贴近MCU放置并从23-29脚同侧短线扇出。

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 23 | PA7 / QSPI1_IO1 | QSPI1_IO1 | 数据1 |
| 24 | PC4 / QSPI1_IO2 | QSPI1_IO2 | 数据2 |
| 25 | PC5 / QSPI1_IO3 | QSPI1_IO3 | 数据3 |
| 26 | PB0 / QSPI1_IO0 | QSPI1_IO0 | 数据0 |
| 27 | PB1 / QSPI1_SCK | QSPI1_SCK | 外部QSPI Flash时钟 |
| 29 | PB10 / QSPI1_CS | QSPI1_CS | 外部QSPI NOR Flash片选；28脚PB2作为间隔脚，不走高速线 |

不可选原因：若改用PB2作为QSPI1_SCK，则组合变为23/24/25/26/28/29，27脚PB1成为间隔，仍不连续；若使用PB6/PB7/PB5/PB4等右下侧组合，则缺少相邻IO2/IO3或会与调试UART/I2C资源冲突，整体距离和绕线更差。

QSPI实现约束：首版建议外扩NOR Flash，不建议把QSPI SRAM/PSRAM作为关键运行RAM。XIP使用时避免read mode D，或按Errata把`XIPR_DCNT`限制为`<= 0x10`；QSPI Cache仅用于XIP Read；user data写/擦使用command port并和XIP代码区隔离。command port DMA读需要word访问且长度为4字节倍数，非对齐尾部用polling或软件裁剪。

### 目标侧DAPLink调试接口

这些信号建议经过目标电压域电平转换/保护后接到ARM 10-pin或20-pin调试口。为满足DAPLink高速JTAG/SWD时序，目标调试信号优先落在SPI复用引脚上。SWDIO/TMS为双向信号，若使用方向控制型电平转换器，需要配合SWDIO_DIR。

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 42 | PA9 / SPI2_SCK | TARGET_SWCLK_TCK | SWD SWCLK / JTAG TCK，使用SPI2_SCK输出时钟；释放PB10给相邻QSPI片选 |
| 11 | PC3 / SPI2_MOSI | TARGET_TDI | JTAG TDI，使用SPI2_MOSI输出数据；SWD模式空闲 |
| 10 | PC2 / SPI2_MISO | TARGET_TDO_SWO | JTAG TDO输入，使用SPI2_MISO采样；SWO可作异步输入方案预留 |
| 9 | PC1 / SPI2_MOSI | TARGET_SWDIO_TMS | SWDIO/TMS复用脚；SWD模式配置为SPI2半双工数据脚，JTAG模式可退为GPIO驱动TMS |
| 8 | PC0 | TARGET_NRST | 目标芯片复位，建议开漏/电平转换 |
| 50 | PA15 | TARGET_NTRST | JTAG nTRST，可选；无JTAG需求可作备用GPIO |
| 19 | PF5 | TARGET_IF_OE | 目标接口电平转换器输出使能，可选但建议预留；释放PB2避免穿插QSPI走线 |
| 18 | PF4 | TARGET_SWDIO_DIR | 方向控制型SWDIO电平转换器方向脚；不用则备用 |

说明：PC1和PC3都具备SPI2_MOSI复用能力，但同一SPI外设不能同时产生两路相互独立的MOSI数据。因此本分配按模式切换使用：JTAG数据移位时PC3作为TDI的SPI2_MOSI，PC1作为TMS GPIO；SWD移位时PC1作为SWDIO的SPI2半双工数据脚，PC3空闲。如果固件要求JTAG的TMS和TDI同时都由硬件SPI独立移位，需要增加外部逻辑/小CPLD，或使用第二路同步SPI/定时器方案，不能只靠单个SPI2完成。SPI应用笔记确认主机半双工通过MOSI作为双向数据脚，因此SWDIO放在SPI2_MOSI复用脚可行。

### 目标UART桥和独立调试TX

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 16 | PA2 / USART2_TX | TARGET_UART_TX | DAPLink虚拟串口TX，接目标RX |
| 17 | PA3 / USART2_RX | TARGET_UART_RX | DAPLink虚拟串口RX，接目标TX |
| 58 | PB6 / USART1_TX | MCU_DEBUG_TX | 本DAPLink控制器调试日志TX-only，接测试点/排针 |
| 59 | PB7 / USART1_RX | MCU_DEBUG_RX，可选 | 可不装；保留作调试输入 |

### I2C调试辅助

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 61 | PB8 / I2C1_SCL | TARGET_I2C_SCL | I2C master/slave debug assist，开漏，外接上拉到合适电压域 |
| 62 | PB9 / I2C1_SDA | TARGET_I2C_SDA | I2C master/slave debug assist，开漏，外接上拉到合适电压域 |

### ADC采样

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 14 | PA0 / ADC1_IN0 | TARGET_VOLTAGE_ADC | 目标电压/VTref采样；必须分压到VDDA范围内 |
| 15 | PA1 / ADC1_IN1 | TARGET_CURRENT_ADC | 目标电流采样；接电流检测放大器输出，范围不超过VDDA |

### LED

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 37 | PC6 | LINK_LED | DAPLink连接/状态灯 |
| 38 | PC7 | DATA_LED | 数据传输/活动灯 |

### 本芯片烧录、调试、产测

| LQFP64脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 46 | PA13 / SWDIO | MCU_SWDIO | 本芯片固件下载/调试；不要复用到目标侧SWD |
| 49 | PA14 / SWCLK | MCU_SWCLK | 本芯片固件下载/调试；不要复用到目标侧SWD |
| 55 | PB3 / SWO | MCU_SWO | 本芯片SWO trace，可选测试点 |
| 7 | NRST | MCU_NRST | 同时接本芯片SWD下载口 |
| 60 | PF11 / BOOT0 | MCU_BOOT0 | 同时接产测/恢复下载控制点 |

### 推荐连接器落点

本芯片下载/产测口建议至少放置以下信号：

| 连接器信号 | MCU引脚/网络 | 说明 |
| --- | --- | --- |
| VTref / 3V3 | 板上3.3 V | 给外部下载器识别电平 |
| GND | GND | 下载器地 |
| SWDIO | PA13 / MCU_SWDIO | 本芯片烧录调试 |
| SWCLK | PA14 / MCU_SWCLK | 本芯片烧录调试 |
| NRST | MCU_NRST | 本芯片复位 |
| SWO | PB3 / MCU_SWO | 可选trace |
| DBG_TX | PB6 / MCU_DEBUG_TX | 可选串口日志TX测试点 |
| BOOT0 | PF11 / MCU_BOOT0 | 可选恢复下载控制 |

目标侧ARM 10-pin调试口建议映射：

| ARM 10-pin信号 | MCU网络 | 说明 |
| --- | --- | --- |
| VTref | TARGET_VOLTAGE_ADC前端 / 目标VTref | 同时送入电平转换器供电参考和ADC分压采样 |
| SWDIO / TMS | TARGET_SWDIO_TMS | PC1，SWD模式为SPI2半双工数据，JTAG模式为TMS |
| SWCLK / TCK | TARGET_SWCLK_TCK | PA9，SPI2_SCK |
| SWO / TDO | TARGET_TDO_SWO | PC2，SPI2_MISO用于JTAG TDO；SWO另按固件采样能力处理 |
| TDI | TARGET_TDI | PC3，SPI2_MOSI用于JTAG TDI；SWD模式可空闲 |
| nRESET | TARGET_NRST | 目标复位 |
| GND | GND | 多个地脚直接接地 |

如果使用20-pin JTAG或自定义全功能接口，再引出TARGET_NTRST、TARGET_UART_TX、TARGET_UART_RX、TARGET_I2C_SCL、TARGET_I2C_SDA、TARGET_CURRENT_ADC前端和目标电源/地。

### 备用GPIO和占用提醒

| 引脚 | 建议用途 |
| --- | --- |
| PA4, PA5 | 保留为SPI1/ROM bootloader测试点，或后续第二路SPI/JTAG同步实验 |
| PF5, PF6, PF7 | 保留GPIO或目标接口控制信号扩展 |
| PB4, PB5 | 保留GPIO |
| PA8, PA11, PA12 | 保留；PA11/PA12可作为OTGFS备份USB D-/D+，本方案主用OTGHS；不用时按Errata避免浮空/模拟模式异常状态 |
| PA9, PC1, PC2, PC3 | 已用于目标侧SPI辅助SWD/JTAG，不再作为普通GPIO分配 |
| PB2 | 位于QSPI近连续组中间，建议不走高速/长线；可作测试点或低速备用GPIO |
| PA7, PC4, PC5, PB0, PB1, PB10 | 已用于QSPI近连续走线组，不再作为普通GPIO分配 |
| PC8, PC9, PC10, PC11, PC12, PD2 | 保留GPIO或后续接口扩展 |

## 引脚冲突检查

- 本芯片自身SWD使用PA13/PA14，目标侧SWD/JTAG使用PA9/PC1/PC2/PC3，不互相占用。
- QSPI使用PA7/PC4/PC5/PB0/PB1/PB10，脚号为23/24/25/26/27/29。AT32F405 LQFP64未提供CS/SCK/IO0~IO3六线完全连续的QSPI复用脚，本方案只是最接近连续的折中；如PCB约束要求六线脚号全连续，应改选其它MCU而不是继续使用AT32F405。
- TARGET_SWDIO_TMS和TARGET_TDI都依赖SPI2_MOSI复用能力，不能在同一时刻作为两路独立SPI输出；本设计按JTAG/SWD模式切换使用，若要求全硬件同步双数据输出，需要外部逻辑或第二同步数据通道。
- USB HS使用专用OTGHS1_D-/D+和OTGHS1_R，另用PB13做VBUS检测；未使用PC9的OTGHS1_OE复用功能，因此PC9保留备用。
- PC13不用于LED输出，因为数据手册说明PC13/PC14/PC15输出驱动能力受限；LED改用PC6/PC7。
- PF0/PF1用于12 MHz无源晶振，不能再作为I2C1复用；I2C改用PB8/PB9。
- PA0/PA1作为ADC输入时必须保证外部电压不超过VDDA范围；FTa引脚在模拟模式下不具备5 V容忍能力。
- AHB超过120 MHz时访问CRM_BPDC/CRM_CTRLSTS有限制；相关寄存器应在升频前访问，或运行中先把AHB降到120 MHz及以下。

## 硬件实现注意事项

- USB HS D+/D-按高速USB差分线处理，保持阻抗、长度匹配和ESD保护；OTGHS1_R的12 kΩ +/-1%电阻靠近MCU。
- 12 MHz晶体、负载电容和PF0/PF1走线要短，远离USB/QSPI高速线。
- OTGHS PHY上电后若未初始化且OTGHS1_R接12 kΩ，官方FAQ说明功耗可能额外增加约35 mA；固件应尽早初始化OTGHS，USB在线期间不建议进入Deepsleep。
- 目标侧调试信号建议通过目标VTref供电的电平转换或保护网络，避免直接把不同电压域硬连到MCU。
- 目标电压采样和目标电流采样前端需要分压/滤波/限流，ADC输入范围按VDDA设计。
- BOOT0必须有确定下拉；NRST建议保留按键、测试点和0.1 uF复位电容。
- 如果后续固件决定只支持SWD而不支持JTAG，可将TARGET_TDI和TARGET_NTRST释放为备用GPIO，但PCB首版建议保留到调试连接器或测试点。
- 目标调试SPI建议在原理图中标注模式约束：JTAG模式为PA9(SCK)+PC3(MOSI/TDI)+PC2(MISO/TDO)+PC1(GPIO/TMS)；SWD模式为PA9(SCK)+PC1(half-duplex data/SWDIO)。
