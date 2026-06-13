# Dedicated GPIO SWD IDCODE Once Trace

日期：2026-06-13

## 目标

为 dedicated GPIO SWD 模式增加一次性 trace，只捕获下一次 SWD DP IDCODE read transfer，避免常规 SWD 流程产生大量记录。

匹配条件：

- APnDP = 0
- RnW = 1
- Addr = 0x00

即 CMSIS-DAP transfer request 只带 `DAP_TRANSFER_RnW`。

## 固件实现

新增 CMSIS-DAP vendor command：

| 命令名 | ID | 功能 |
|---|---:|---|
| `CMD_TRACE_ENABLE_IDCODE_ONCE` | `0x86` | 清空 trace 并 arm，只捕获下一次 DP IDCODE read |
| `CMD_TRACE_DISABLE` | `0x87` | 关闭 trace |
| `CMD_TRACE_CLEAR` | `0x88` | 清空 buffer，并解除 enable/armed 状态 |
| `CMD_TRACE_GET_INFO` | `0x89` | 返回 trace 元信息 |
| `CMD_TRACE_READ` | `0x8A` | 使用 `offset + length` 分块读取 trace bytes |

trace record 结构：

```c
typedef struct {
    uint16_t tag;
    uint16_t arg;
    uint32_t t;
} swd_trace_t;
```

`CMD_TRACE_GET_INFO` 返回：

- `timer_freq_hz`
- `buffer_size`
- `write_index`
- `overflow_count`
- `enabled`
- `armed_once`
- `record_size`
- `captured`

当前固定 RAM buffer 为 128 条记录，每条 8 bytes，总计 1024 bytes。热路径只做固定 buffer 写入，不做 `printf` / `ESP_LOG` / `malloc` / 显式锁。

## Trace 点

trace 只在匹配 DP IDCODE read 的 `SWD_TransferFast()` 中生效，记录以下事件：

| tag | 名称 | arg |
|---:|---|---|
| 1 | `TRANSFER_START` | request low16 |
| 2 | `REQUEST_END` | request parity bit |
| 3 | `TURNAROUND_START` | configured turnaround cycles |
| 4 | `ACK_SAMPLE` | `(sample_index << 8) | sampled_bit` |
| 5 | `ACK_VALUE` | 3-bit ack value |
| 6 | `DATA_START` | 0 |
| 7 | `DATA_END` | read data low16 |
| 8 | `PARITY_CHECK` | `(computed_parity << 8) | sampled_parity_bit` |
| 9 | `TRANSFER_END` | final ack |

`CMD_TRACE_ENABLE_IDCODE_ONCE` 后，第一次匹配的 IDCODE transfer 开始时会拉高 `DEBUG_MARK` GPIO，transfer 结束时拉低，并自动关闭 trace，置 `captured = 1`。

## 计时源说明

当前热路径使用 `esp_cpu_get_cycle_count()` 读取 CPU cycle counter，并在 `timer_freq_hz` 中返回当前 CPU clock。这样满足低扰动要求：读计数无 malloc、无日志、无显式锁，适合放在 `IRAM_ATTR` trace helper 中。

没有直接在热路径使用 ESP-IDF GPTimer driver 的原因：本机 ESP-IDF 6.2 的 `gptimer_get_raw_count()` 内部会进入 `portENTER_CRITICAL_SAFE()`，与本次“不锁”的要求冲突。若后续硬性要求 80 MHz GPTimer tick，需要改用更底层的 timer LL/HAL 读数路径，并单独评估对 SWD bitbang 时序的扰动。

## PC 工具流程

`code/hbprobe/tools/hbprobe_bulk.py` 新增命令：

- `trace-clear`
- `trace-enable-idcode-once`
- `trace-disable`
- `trace-info`
- `trace-read --offset N --length N`
- `swd-trace-idcode`

推荐一键流程：

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py swd-trace-idcode \
  --clock-khz 10000 \
  --csv-output swd_idcode_trace.csv
```

该流程会：

1. 将 SWD I/O mode 设为 `dedicated`，除非指定 `--skip-mode`
2. 执行 CMSIS-DAP SWD connect/clock/configure，除非指定 `--skip-dap-init`
3. `trace-clear`
4. `trace-enable-idcode-once`
5. 执行一次 SWD DP IDCODE read
6. `trace-info`
7. 按 `offset + length` 分块读取 trace
8. 输出 CSV：

```csv
tag,arg,absolute_tick,delta_tick,delta_ns
```

如果 IDCODE read 返回 WAIT/FAULT，脚本仍会继续读取 trace 并输出 CSV，ack 状态会写到 stderr，便于调试失败时序。

## 验证

已完成：

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`
- `. /Users/franklong/esp/esp-idf/export.sh && idf.py build`

构建结果：

- `hbprobe.bin` size: `0xb07e0`
- app partition 剩余：`0x4f820` bytes，约 31%

未完成：

- 未连接目标板执行真实 SWD DP IDCODE trace 抓取。
- 当前系统 Python 缺少 `pyusb`，因此未运行 `hbprobe_bulk.py --help` 或实机 USB 命令；脚本语法检查已通过。

