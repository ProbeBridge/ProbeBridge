# TODO

## 40MHz input reliability product-board calibration

目的：把40MHz输入可靠性从当前开发板/杜邦线软件验证项，转为产品PCB的PI/SI定标项。

背景：

- 当前开发板使用20mm左右杜邦线、交叉走线和临时GND缠绕，40MHz边沿的反射、串扰和时钟/数据偏斜不可控。
- 开发板测试可以验证P4软件路径、PRLE/raw-buffer路径、PC端解码与导出，但不能作为产品板40MHz输入可靠性承诺。
- 用户已确认该功能需要重新画产品电路板后再做正式定标。

待办：

- 产品PCB上设计受控阻抗/短回流路径的LA输入、采样时钟和测试源连接。
- 增加可调驱动强度、串联阻尼、电平转换器传播延迟一致性和地参考验证点。
- 用同一套counter/gray/SPI/UART测试，在0~40MHz范围内扫频并记录误码、gap、边沿裕量。
- 对内部采样与外部时钟采样分别给出最大可靠频率和推荐接线/探头条件。
- 将开发板40MHz失败或边缘结果标记为SI风险，不归类为P4软件功能失败。

判定标准：

- 产品板在目标探头/线缆条件下通过16ch counter/gray连续性验证。
- 40MHz输入可靠性结果包含温度、电压、线缆长度、驱动强度和电平转换配置。
- 若产品板仍存在边缘问题，降级规格或转入Plus前端方案，而不是在开发板上继续用软件规避SI问题。

## Normal LA start `0x101` reliability

目的：修复旧 normal streaming `la-capture` 路径在5MHz启动阶段偶发/当前复现的`last_error=0x101`，保证产品基础采样路径可用。

现象：

- `hbprobe_bulk.py la-capture --sample-rate 5000000`在控制启动阶段失败，PC端表现为USB pipe/control错误。
- 失败后LA status显示`last_error=0x101`。
- 不启动pattern源时也会复现，因此不是测试波形源导致。
- PRLE direct-internal-pair路径可以运行，说明该问题应单独定位normal LA的PARLIO/内部RAM/队列资源初始化路径。

待办：

- 在`hbprobe_la_start()`和`hbprobe_la_create_parlio()`附近增加精确stage/error记录，定位`0x101`来自哪个ESP-IDF调用。
- 检查normal LA启动时内部DMA buffer、PARLIO RX unit、BitScrambler、raw ring、USB aggregate buffer的分配顺序与失败回滚。
- 复核内部RAM静态占用和最大连续块需求，必要时把normal LA必须资源静态化。
- 确认PRLE profiling新增RAM tick ring没有引入normal LA可用内存退化。
- 修复后重复运行`la-capture --sample-rate 5000000 --seconds 1 --quiet`和`la-capture-pattern --sample-rate 5000000`。

判定标准：

- 5MHz normal streaming连续多次启动成功。
- `rx_overflow=0`、`comp_overflow=0`、`usb_overflow=0`。
- 失败时能输出明确stage和具体ESP-IDF错误码，而不是只看到USB pipe错误。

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
