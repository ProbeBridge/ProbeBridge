# Dedicated GPIO SWD Single Transfer Benchmark

日期：2026-06-13

## 目标

为 dedicated GPIO SWD 模式增加单次 `SWD_TransferFast()` micro-benchmark，并拆分测量三个阶段的 cycle 开销：

1. `request`
   - start bit
   - APnDP/RnW/A[3:2]
   - request parity
   - stop/park
2. `turnaround_ack`
   - host release SWDIO
   - first turnaround
   - 3-bit ACK sampling
3. `data_parity_turnaround`
   - OK read: 32-bit data + parity + return turnaround
   - OK write: write turnaround + 32-bit data + parity
   - WAIT/FAULT/protocol error:按现有 CMSIS-DAP fast path 的 dummy/backoff 分支计时

同时保留整次 transfer 的 `total` 计时和空测量开销 `measure_overhead`。

## 固件实现

新增 CMSIS-DAP vendor command：

| 命令名 | ID | 请求 payload | 返回 |
|---|---:|---|---|
| `CMD_SWD_BENCH_SINGLE_TRANSFER` | `0x8B` | `uint32_t request, uint32_t write_data, uint32_t iterations` | `hbprobe_swd_bench_result_t` |

benchmark 只在 dedicated GPIO 模式下运行：

- `io_mode == HBPROBE_SWD_IO_DEDICATED`
- `hbprobe_dedicated_io_enabled() == true`

否则返回 `status & 0x1`，不执行 transfer。

实现方式：

- 不复制 SWD fast path。
- 在现有 `SWD_TransferFast()` 中加入仅 benchmark 激活时生效的阶段时间戳。
- benchmark 循环中设置 `s_swd_bench_phase_active = 1`，调用原 `SWD_TransferFast()`，再汇总阶段 cycles。
- 使用 CPU cycle counter，`timer_freq_hz` 返回当前 CPU clock。
- benchmark 开始前关闭 one-shot trace，避免 trace 对时序造成额外扰动。
- 最大迭代数限制为 `1,000,000`，超过后设置 `status & 0x2`。

返回结构包含：

- request/write_data/iterations
- timer_freq_hz
- io_mode/dedicated_enabled/fast_clock/turnaround/idle_cycles
- ack 分布：OK/WAIT/FAULT/ERROR/protocol
- last_ack/last_data
- total min/max/sum cycles
- request min/max/sum cycles
- turnaround_ack min/max/sum cycles
- data_parity_turnaround min/max/sum cycles
- measure_overhead min/max/sum cycles

## PC 工具

`code/hbprobe/tools/hbprobe_bulk.py` 新增：

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py swd-bench-transfer \
  --iterations 1000 \
  --clock-khz 10000 \
  --swd-request 0x02
```

默认 `--swd-request 0x02`，即 DP IDCODE read。

脚本默认会：

1. 将 SWD I/O mode 设为 `dedicated`
2. 执行 CMSIS-DAP SWD connect/clock/configure
3. 发送 `CMD_SWD_BENCH_SINGLE_TRANSFER`
4. 输出 CSV 形式的阶段统计：

```csv
phase,avg_cycles,min_cycles,max_cycles,avg_ns,min_ns,max_ns
```

## 本机实测

本次已通过应用态 vendor command 进入 ROM，烧录新固件后执行 benchmark。

烧录端口：

```text
/dev/cu.usbmodem11301
```

烧录结果：

```text
Chip type: ESP32-P4 revision v1.3
USB mode: USB-OTG
MAC: 30:ed:a0:e3:49:09
hbprobe.bin binary size 0xb0cf0
flash write verified
```

benchmark 命令：

```bash
.venv-hbprobe-tools/bin/python code/hbprobe/tools/hbprobe_bulk.py \
  swd-bench-transfer --iterations 1000 --clock-khz 10000
```

输出：

```text
request=0x02 iterations=1000 status=0x00000000 timer=360000000Hz
ack ok/wait/fault/error/protocol=0/0/0/0/1000 last_ack=0x00 last_data=0x00000000
io_mode=5 dedicated=1 fast_clock=1 turnaround=1 idle=0
phase,avg_cycles,min_cycles,max_cycles,avg_ns,min_ns,max_ns
total,3628.016,3228,5250,10077.8,8966.7,14583.3
request,765.075,754,1036,2125.2,2094.4,2877.8
turnaround_ack,428.119,407,507,1189.2,1130.6,1408.3
data_parity_turnaround,2330.045,1955,3914,6472.3,5430.6,10872.2
measure_overhead,13.010,13,17,36.1,36.1,47.2
```

## 结论

benchmark 机制已经可用，并能拆出 request、turnaround+ACK、data/parity/turnaround 三段开销。

本次硬件实测没有得到 SWD OK ACK，1000 次均为 protocol ack `0x00`。因此这组数据里的 `data_parity_turnaround` 实际测到的是 protocol-error backoff 分支，不是真正 DP IDCODE OK read 的 32-bit data/parity/return-turnaround 成本。

下一步在 SWD 目标线接好后，重新执行同一命令。期望结果应为：

```text
ack ok/wait/fault/error/protocol=1000/0/0/0/0
```

只有在 ACK OK 时，`data_parity_turnaround` 才代表真实 read/write data phase。

## 验证

已完成：

- `.venv-hbprobe-tools/bin/python -m pip install pyusb libusb-package`
- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`
- `. /Users/franklong/esp/esp-idf/export.sh && idf.py build`
- 通过 boot-rom vendor command 进入 ROM
- `idf.py -p /dev/cu.usbmodem11301 flash`
- 应用态运行 `swd-bench-transfer`

未完成：

- 未获得 SWD OK ACK，因此尚未得到真实 OK read/write data phase 的阶段开销。

