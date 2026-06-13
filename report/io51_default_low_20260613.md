# IO51 Default Low

日期：2026-06-13

## 目标

将 ESP32-P4 GPIO51 在 HBProbe 固件启动后默认配置为输出低电平，避免该引脚悬空或默认高电平影响外部电路。

## 实现

在 `code/hbprobe/main/main.c` 中新增：

- `BOARD_DEFAULT_LOW_GPIO GPIO_NUM_51`
- `board_default_gpio_init()`

初始化顺序：

1. `board_power_init()`
2. `board_default_gpio_init()`
3. profile / DAP / TinyUSB 等后续初始化

`board_default_gpio_init()` 行为：

- `gpio_reset_pin(GPIO_NUM_51)`
- `gpio_set_level(GPIO_NUM_51, 0)`
- 配置为 `GPIO_MODE_OUTPUT`
- 禁用内部 pull-up / pull-down
- 禁用中断
- drive capability 设置为 `GPIO_DRIVE_CAP_1`
- 再次 `gpio_set_level(GPIO_NUM_51, 0)`

先写输出电平再切换为输出模式，尽量减少应用启动阶段切为输出时的毛刺风险。

## 验证

已完成：

- `. /Users/franklong/esp/esp-idf/export.sh && idf.py build`
- `hbprobe.bin` size: `0xb0db0`
- 通过 HBProbe vendor `boot-rom` command 进入 ESP32-P4 ROM 下载模式
- `idf.py -p /dev/cu.usbmodem11301 flash`
- esptool 写入并 hash verify 通过
- 复位后应用态 vendor `stats` command 正常返回：

```text
{'magic': 1213419572, 'version': 1, 'mode': 0, 'rx_bytes': 0, 'tx_bytes': 0, 'rx_packets': 0, 'tx_packets': 0, 'rx_dropped': 0, 'usb_speed': 2, 'reserved': 0}
```

未完成：

- 未用万用表或逻辑分析仪直接量测 GPIO51 电平；当前验证覆盖固件构建、烧录和应用态运行。

