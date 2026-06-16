# TODO

## LA D15 trigger validation

目的：将D15/LA15作为触发输入通道，验证产品路径中的触发能力。

待办：

- 使用当前接线中D15/LA15作为触发输入，先测idle GPIO interrupt粗触发。
- 在direct raw-buffer capture运行时测试D15同pad触发，确认GPIO中断不会干扰PARLIO采样。
- 在PRLE mixed RLE/RAW产品路径运行时测试D15触发，记录触发后post-trigger停止是否可靠。
- 对比内部采样时钟与外部RX clock两种模式下的D15触发行为。
- 输出触发时间戳、触发时bytes/sample快照、post-trigger样本数、overflow计数。

判定标准：

- D15触发计数准确，无重复触发。
- 触发后能按配置post-trigger停止采样。
- `rx_overflow`、`encode_overflow`、`psram_overflow`不因启用触发而新增。
- 若同pad触发不可用，记录需要额外触发fanout GPIO的硬件限制。

## ESP32-P4 USB HS benchmark

目的：确认ESP32-P4在本项目LA stream场景下的USB HS vendor bulk持续吞吐，避免只按480 Mbit/s理论值或MSC/CDC示例数据估算。

待办：

- 编写ESP-IDF/TinyUSB vendor bulk设备例程，使用USB HS口连续向PC发送递增序号的数据块。
- 分别测试payload block size：512 B、1 KB、4 KB、16 KB、32 KB、64 KB。
- 分别测试buffer位置和路径：L2MEM直接发送、PSRAM staging、L2MEM到USB双缓冲。
- PC端编写接收benchmark工具，统计持续吞吐、丢包、seq gap、抖动和CPU占用。
- 连续运行至少10分钟，记录稳定吞吐和最差1秒吞吐。
- 同时枚举CDC/CMSIS-DAP/vendor复合设备，测试LA stream占满带宽时其它接口是否受影响。
- 加入反向控制流量测试：PC下发start/stop/config命令时，bulk IN吞吐是否出现明显跌落。
- 验证overflow策略：当设备端USB TX队列积压超过阈值时，能否停止采样并上报`ERROR_STREAM_BANDWIDTH_EXCEEDED`。

判定标准：

- 保守可用线：vendor bulk持续吞吐达到10-15 MB/s，10分钟无seq gap。
- 目标线：vendor bulk持续吞吐达到20-30 MB/s，10分钟无seq gap。
- 若稳定吞吐低于20 MB/s，LA stream规格必须优先依赖FPGA压缩，并限制raw stream采样率/通道数。
- 若需要30 MB/s以上稳定数据面，应重新评估CH346、FT2232H或其它专用USB FIFO方案。

输出物：

- benchmark固件源码。
- PC端benchmark工具源码。
- CSV原始结果。
- 吞吐/抖动图表。
- 对LA stream规格的更新建议。
