# ESP32-P4 DAPLink V2 HS + LA + USB Bridge Pin分配方案

日期：2026-06-06

## 结论

本方案面向`ESP32-P4NRW32X / v3.2或更新版本`，目标功能为：

- USB HS主通信口：CMSIS-DAP v2 / LA / USB-I2C-SPI-GPIO bridge复合设备
- 目标侧SWD/JTAG调试口
- 16通道基础逻辑分析仪
- USB转I2C、SPI、GPIO bridge
- 目标UART桥、目标电压/电流ADC采样、状态LED
- ESP32-P4自身下载、调试、复位和启动控制

核心分配原则：

- `DM/DP`专用作USB 2.0 HS业务口。
- `FLASH_*`专用作启动SPI Flash，不复用。
- `GPIO24/GPIO25`保留给USB Serial/JTAG下载调试口。
- `GPIO34~GPIO38`是strapping/启动相关脚，不接目标侧接口，避免目标电平影响启动。
- 目标DAP使用`GPIO28~GPIO33`这一组靠近且带SPI2 IO MUX的引脚，并固定由GP-SPI2承担高速SWD/JTAG辅助时序。
- GP-SPI3不再用于目标DAP，保留给USB-SPI bridge、后续FPGA控制口或LA复用数据/控制链路。
- LA优先使用两组物理连续GPIO：`GPIO39~GPIO48`和`GPIO6~GPIO11`。

## 关键不可复用引脚

| QFN104脚号 | 引脚 | 分配 | 说明 |
| --- | --- | --- | --- |
| 49 | DM | USB_HS_DM | USB 2.0 HS OTG D-，主业务USB口 |
| 50 | DP | USB_HS_DP | USB 2.0 HS OTG D+，主业务USB口 |
| 51 | VDD_USBPHY | USB_PHY_3V3 | USB PHY供电，按硬件指南去耦 |
| 27 | FLASH_CS | EXT_FLASH_CS | 启动Flash片选，专用 |
| 28 | FLASH_Q | EXT_FLASH_Q | 启动Flash DO，专用 |
| 29 | FLASH_WP | EXT_FLASH_WP | 启动Flash WP，专用 |
| 31 | FLASH_HOLD | EXT_FLASH_HOLD | 启动Flash HOLD，专用 |
| 32 | FLASH_CK | EXT_FLASH_CK | 启动Flash时钟，专用 |
| 33 | FLASH_D | EXT_FLASH_D | 启动Flash DI，专用 |
| 99 | XTAL_N | XTAL_N | 主晶振 |
| 100 | XTAL_P | XTAL_P | 主晶振 |
| 103 | CHIP_PU | CHIP_PU / RESET | ESP32-P4芯片使能/复位，外接RC和复位按键 |

## 自身下载、调试、启动

| QFN104脚号 | GPIO | 分配 | 说明 |
| --- | --- | --- | --- |
| 52 | GPIO24 / USB1P1_N0 | USB_SERIAL_JTAG_DM | USB Serial/JTAG D-，用于ESP32-P4下载/日志/调试 |
| 53 | GPIO25 / USB1P1_P0 | USB_SERIAL_JTAG_DP | USB Serial/JTAG D+，用于ESP32-P4下载/日志/调试 |
| 55 | GPIO26 / USB1P1_N1 | USB_FS_DM_SPARE | 可选USB FS OTG D-；首版建议只引测试点，不接目标接口 |
| 56 | GPIO27 / USB1P1_P1 | USB_FS_DP_SPARE | 可选USB FS OTG D+；首版建议只引测试点，不接目标接口 |
| 65 | GPIO34 | STRAP_JTAG_SRC | strapping脚，保留上/下拉配置和测试点，不接目标侧 |
| 66 | GPIO35 | STRAP_BOOT_MODE0 | boot mode strapping，默认弱上拉；可接下载按键/测试点 |
| 68 | GPIO36 | STRAP_ROM_PRINT | ROM打印控制strapping，保留测试点 |
| 69 | GPIO37 / UART0_TXD | STRAP_UART0_TX | strapping + UART0 TX；仅作本机产测测试点 |
| 70 | GPIO38 / UART0_RXD | STRAP_UART0_RX | strapping + UART0 RX；仅作本机产测测试点 |

说明：ESP32-P4的boot mode由`GPIO35~GPIO38`采样决定，`GPIO34`影响JTAG信号源。它们复位时不能被目标板、排线或电平转换器拉到不确定状态。

## 目标侧DAP SWD/JTAG接口

目标侧信号建议全部经过目标VTref供电的电平转换/保护后再接ARM 10-pin/20-pin接口。

| QFN104脚号 | GPIO / 复用 | 分配 | 说明 |
| --- | --- | --- | --- |
| 60 | GPIO30 / SPI2_CK_PAD | TARGET_SWCLK_TCK | SWD SWCLK / JTAG TCK，优先用SPI2时钟输出 |
| 58 | GPIO29 / SPI2_D_PAD | TARGET_TDI | JTAG TDI，SPI2数据输出线 |
| 61 | GPIO31 / SPI2_Q_PAD | TARGET_TDO | JTAG TDO输入，SPI2数据输入线 |
| 63 | GPIO32 / SPI2_HOLD_PAD | TARGET_SWDIO_TMS | SWDIO/TMS，作为SPI2扩展数据线/GPIO候选；SWD半双工高速路径需固件验证 |
| 64 | GPIO33 / SPI2_WP_PAD | TARGET_NRST | 目标复位，建议开漏或经电平转换 |
| 57 | GPIO28 / SPI2_CS_PAD | TARGET_NTRST | JTAG nTRST，可选；无JTAG需求可作目标接口控制 |
| 92 | GPIO49 / ADC2_CH0 | TARGET_IF_OE | 目标接口电平转换器OE，可选 |
| 93 | GPIO50 / ADC2_CH1 | TARGET_SWDIO_DIR | 方向控制型SWDIO电平转换器方向脚，可选 |

实现约束：

- GP-SPI2资源固定归目标侧SWD/JTAG使用，不与USB-SPI bridge、LA扩展或FPGA控制口复用，避免高速调试路径被其它功能抢占。
- `GPIO30/29/31`可作为最清晰的`SCK/MOSI/MISO`三线SPI时序基础。
- `TARGET_SWDIO_TMS`放在`GPIO32 / SPI2_HOLD_PAD`，目的是保留“用SPI2扩展数据线或半双工数据路径加速SWDIO”的可能性。
- ESP32-P4是否能用标准ESP-IDF SPI驱动直接把`GPIO32`当作单线半双工SWDIO，需要样机验证；若驱动层不支持，必须保留GPIO bitbang控制路径实现`SWDIO`输出、读回采样、turnaround和idle/park序列。
- SWD实现建议分两档：GP-SPI2用于长transfer高速路径，GPIO bitbang用于line reset、request、ACK读回、turnaround、park/idle、异常恢复和低/中速兼容路径。
- GPIO bitbang路径下仍使用`GPIO30`作为`SWCLK`输出候选、`GPIO32`作为`SWDIO`双向候选、`GPIO50`控制`SWDIO_DIR`，电平转换器方向切换必须早于目标驱动SWDIO的turnaround窗口。
- RMT不参与SWD时序，保留给SWO接收。
- JTAG模式下，TDI和TMS是两路独立数据流，单个普通SPI不能同时硬件移位两路独立数据；需要SPI+GPIO混合，或外部小逻辑/CPLD。

## 16通道逻辑分析仪

LA输入全部建议加串联电阻、ESD/限压保护和可选电平转换。若只支持3.3 V目标，仍建议每路预留保护器件位。

| LA通道 | QFN104脚号 | GPIO | 说明 |
| --- | --- | --- | --- |
| LA0 | 80 | GPIO39 | 第一组连续LA，总线低位 |
| LA1 | 81 | GPIO40 | 第一组连续LA |
| LA2 | 82 | GPIO41 | 第一组连续LA |
| LA3 | 83 | GPIO42 | 第一组连续LA |
| LA4 | 84 | GPIO43 | 第一组连续LA |
| LA5 | 86 | GPIO44 | 第一组连续LA |
| LA6 | 87 | GPIO45 | 第一组连续LA |
| LA7 | 88 | GPIO46 | 第一组连续LA |
| LA8 | 89 | GPIO47 | 第一组连续LA |
| LA9 | 90 | GPIO48 | 第一组连续LA |
| LA10 | 6 | GPIO6 | 第二组连续LA |
| LA11 | 7 | GPIO7 | 第二组连续LA |
| LA12 | 8 | GPIO8 | 第二组连续LA |
| LA13 | 10 | GPIO9 | 第二组连续LA |
| LA14 | 11 | GPIO10 | 第二组连续LA |
| LA15 | 12 | GPIO11 | 第二组连续LA |

说明：

- `GPIO39~GPIO48`物理脚号集中在80~90脚，适合作为主LA header。
- `GPIO6~GPIO11`物理脚号集中在6~12脚，适合作为扩展LA header。
- ESP32-P4 PARLIO支持1/2/4/8/16-bit宽度和GDMA，LA采集建议用PARLIO RX + GDMA写L2MEM环形缓冲，再批量搬运到PSRAM/USB。
- 若板级只做8通道LA，可只装`LA0~LA7`。

## USB转SPI Bridge / GP-SPI3复用

这组SPI bridge建议固定使用GP-SPI3，通过GPIO Matrix映射到下列引脚。不使用启动Flash专用`FLASH_*`，也不使用目标DAP的GP-SPI2直连组。若后续加入FPGA高配LA前端，GP-SPI3也可复用为P4到FPGA的配置/控制SPI；LA高速数据面仍建议走PARLIO并口、USB FIFO或其它专用链路。

| QFN104脚号 | GPIO | 分配 | 说明 |
| --- | --- | --- | --- |
| 13 | GPIO12 | GPSPI3_SCK / BRIDGE_SPI_SCK | USB-SPI bridge或FPGA配置时钟 |
| 14 | GPIO13 | GPSPI3_MOSI / BRIDGE_SPI_MOSI | USB-SPI bridge MOSI或FPGA配置写入 |
| 15 | GPIO14 | GPSPI3_MISO / BRIDGE_SPI_MISO | USB-SPI bridge MISO；若FPGA配置只写，可改作状态输入 |
| 16 | GPIO15 | GPSPI3_CS0 / BRIDGE_SPI_CS0 | SPI片选0 / FPGA配置片选 |
| 22 | GPIO20 | GPSPI3_CS1 / BRIDGE_SPI_CS1 | SPI片选1/备用GPIO |
| 23 | GPIO21 | BRIDGE_SPI_INT / FPGA_IRQ | 外设IRQ/DRDY输入或FPGA状态中断 |

说明：这组脚靠近且避开启动strapping，适合接到用户扩展排针或高配版FPGA控制口。GP-SPI3通过GPIO Matrix映射时，高速时序裕量需样机验证；目标SWD/JTAG不得借用GP-SPI3，以保持DAP时序资源独立。

## USB转I2C Bridge

| QFN104脚号 | GPIO | 分配 | 说明 |
| --- | --- | --- | --- |
| 24 | GPIO22 | BRIDGE_I2C_SCL | I2C master/slave debug assist，开漏，上拉到目标/用户电压域 |
| 25 | GPIO23 | BRIDGE_I2C_SDA | I2C master/slave debug assist，开漏，上拉到目标/用户电压域 |

说明：旧ESP32-P4 v0/v1/v1.3有`I2C-308` errata，新设计建议使用`ESP32-P4NRW32X / v3.2+`；若使用旧片，I2C slave multiple-read必须按errata配置FIFO相关模式。

## 目标UART桥、ADC、LED、GPIO Bridge

| QFN104脚号 | GPIO / 功能 | 分配 | 说明 |
| --- | --- | --- | --- |
| 17 | GPIO16 / ADC1_CH0 | TARGET_VOLTAGE_ADC | 目标VTref/电压采样，外部分压到ADC范围 |
| 18 | GPIO17 / ADC1_CH1 | TARGET_CURRENT_ADC | 目标电流检测放大器输出采样 |
| 19 | GPIO18 | TARGET_UART_TX | USB CDC UART桥TX，接目标RX |
| 20 | GPIO19 | TARGET_UART_RX | USB CDC UART桥RX，接目标TX |
| 94 | GPIO51 / ADC2_CH2 | TARGET_VREF_PRESENT | 目标电压存在检测/电平转换状态输入，可选；主电压数值仍由GPIO16 ADC采样 |
| 95 | GPIO52 / ADC2_CH3 | USER_GPIO0 | USB-GPIO bridge备用 |
| 97 | GPIO53 / ADC2_CH4 | LINK_LED | DAPLink连接/状态灯 |
| 98 | GPIO54 / ADC2_CH5 | DATA_LED | 数据传输/LA采集活动灯 |

说明：`GPIO49~GPIO54`也有ADC2功能。若后续需要更多模拟输入，可把LED移到其它普通GPIO，释放ADC2通道。

## 推荐连接器落点

### 主USB-C业务口

| 连接器信号 | ESP32-P4网络 | 说明 |
| --- | --- | --- |
| D- | USB_HS_DM | QFN104 pin 49 |
| D+ | USB_HS_DP | QFN104 pin 50 |
| VBUS | USB_VBUS_SENSE | 经分压/保护接到空闲GPIO或比较器，具体按Type-C电源方案定 |
| CC1/CC2 | USB_CC1/USB_CC2 | 下拉Rd，设备模式；如要供电控制另加Type-C控制器 |
| GND | GND | 完整地参考 |

### ESP32-P4下载/调试口

| 连接器信号 | ESP32-P4网络 |
| --- | --- |
| USB_D- | USB_SERIAL_JTAG_DM / GPIO24 |
| USB_D+ | USB_SERIAL_JTAG_DP / GPIO25 |
| EN/RESET | CHIP_PU |
| BOOT | GPIO35，经按键/电阻控制进入Joint Download Boot |
| GND | GND |

### 目标ARM 10-pin/20-pin接口

| ARM信号 | ESP32-P4网络 |
| --- | --- |
| VTref | TARGET_VREF，经采样/电平转换供电检测 |
| SWDIO / TMS | TARGET_SWDIO_TMS / GPIO32 |
| SWCLK / TCK | TARGET_SWCLK_TCK / GPIO30 |
| SWO / TDO | TARGET_TDO / GPIO31 |
| TDI | TARGET_TDI / GPIO29 |
| nRESET | TARGET_NRST / GPIO33 |
| nTRST | TARGET_NTRST / GPIO28，可选 |
| GND | GND |

### 用户Bridge/LA接口

建议把`GPIO39~GPIO48`做成10pin/12pin主LA排针，旁边放`GPIO6~GPIO11`扩展LA排针。SPI/I2C bridge单独放一组低速扩展排针，避免LA高速采样线和bridge飞线混在一起。

## 冲突和风险检查

- 未复用`FLASH_*`启动Flash专用脚。
- 未把`GPIO34~GPIO38`接到目标接口；这些脚只做strapping/本机产测，降低启动失败风险。
- USB HS业务口使用专用`DM/DP`，USB Serial/JTAG使用`GPIO24/GPIO25`，两者分离。
- DAP目标时序使用`GPIO28~GPIO33`同侧一组脚，并固定占用GP-SPI2，便于短线连接到电平转换器且不与bridge/LA复用。
- GP-SPI3保留给USB-SPI bridge、FPGA配置口或LA相关控制链路。
- LA主通道使用`GPIO39~GPIO48`物理集中脚，适合做等长和保护阵列。
- SPI bridge和I2C bridge避开LA主通道，允许LA与bridge基本并存。
- `TARGET_SWDIO_TMS`的SPI半双工硬件加速仍需验证；如果ESP-IDF SPI驱动无法满足，应改用GPIO bitbang控制路径或外部小逻辑。

## 首版样机验证项

1. USB HS复合设备：CMSIS-DAP bulk + CDC + vendor LA/bridge端点同时枚举和吞吐。
2. SWD GP-SPI2高速路径：`GPIO30`时钟 + `GPIO32`半双工SWDIO在目标VTref电平转换后的最高稳定频率。
3. SWD GPIO bitbang控制路径：line reset、request、ACK读回、turnaround、park/idle、异常恢复和低/中速批量读写。
4. SWO：`TARGET_TDO/SWO / GPIO31`经RMT RX捕获NRZ UART trace，验证baud恢复、丢包和USB上传。
5. JTAG：`GPIO30/29/31/32`混合SPI/GPIO路径下TCK/TDI/TDO/TMS时序。
6. LA：`GPIO39~GPIO48` 8/10通道和`GPIO6~GPIO11`扩展通道的PARLIO RX + GDMA采样稳定性。
7. Bridge：SPI/I2C/GPIO和LA/DAP并发时的USB带宽调度与丢包情况。
