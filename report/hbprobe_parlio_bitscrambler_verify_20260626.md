# HBProbe PARLIO RX -> BitScrambler 验证进展

日期: 2026-06-26

## 本轮目标

为 LA 输入链路增加一个独立验证路径，绕过 encoder、PSRAM、PRLE 和上传压缩路径，只验证:

`TX counter/static pattern -> PARLIO RX -> dynamic BitScrambler -> EP0 读取原始输出`

本轮约束:

- 异常且原因不明时，不做预处理、旋转、offset 补偿或相位修正。
- device 端只输出 BitScrambler 的原始结果，host 端按当前假设解析并直接校验。
- 生产 encoder 不应关心通道映射，通道映射验证先放在独立 debug 路径完成。

## 已完成内容

新增 device 端独立验证模块:

- `code/hbprobe/main/hb_la_parlio_raw_debug.c`
  - 直接采集 PARLIO RX 的 16-bit raw sample，用于确认进入 BitScrambler 前的数据。
  - 默认外部 RX clock，GPIO16，下降沿采样。
  - RX data GPIO 固定为当前板级映射: GPIO39..50, GPIO52..54, GPIO11。
- `code/hbprobe/main/hb_la_bs_verify.c`
  - 单独创建 PARLIO RX + RX BitScrambler，不进入现有 LA encoder。
  - 动态生成 BitScrambler 程序，并回传 resolved channel map。
  - 默认 `enabled_mask=0xffff`、`raw_mask=0xffff`，请求 65536 个 sample。
  - 输出缓存按 sample * 2 字节读取，host 端直接校验。

新增 host 端工具:

- `code/hbprobe/tools/hb_la_parlio_raw_debug.py`
  - 读取直接 PARLIO raw sample。
  - 支持 `counter16`、`gray16`、`walking16`、`static16` 检查。
- `code/hbprobe/tools/hb_la_bs_verify.py`
  - 控制 TX 端输出 counter/static 等 pattern。
  - 启动 RX 端 BitScrambler 验证路径。
  - 读取 BitScrambler 输出，并按当前 pair-byte 假设还原 logical sample。
  - 校验 device 回传的 dynamic channel map。

USB vendor request 已增加:

- `0x6A..0x6E`: PARLIO raw debug config/start/info/read/clear
- `0x6F..0x73`: BitScrambler verify config/start/info/read/clear

## 当前验证结果

静态 GPIO 线序检查已在上一份报告中完成:

- 报告: `report/hbprobe_gpio_wire_check_20260626.md`
- 结果: TX D0..D15 与 RX 物理 GPIO 静态连接一致，TX CLK -> RX CLK 也一致。

本轮已构建并烧录 RX 固件，编译通过:

```text
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

host 脚本语法检查通过:

```text
python3 -m py_compile code/hbprobe/tools/hb_la_bs_verify.py
```

第一次 BitScrambler identity map counter16 测试:

```text
python3 code/hbprobe/tools/hb_la_bs_verify.py \
  --tb-port /dev/cu.usbmodem1401 \
  --tx-pattern counter16 --pattern counter16 \
  --frequency-hz 1000000 --sample-rate-hz 1000000 \
  --enabled-mask 0xffff --raw-mask 0xffff \
  --samples 65536 --rx-sample-edge neg \
  --raw-output /tmp/hb_bs_verify_counter16_identity.bin \
  --json-output /tmp/hb_bs_verify_counter16_identity.json
```

结果:

- capture 完成: `65536/65536` samples, `131072` bytes。
- overflow: 0。
- map check: PASS。
- identity map: `logical_to_physical=0,1,2,...,15`。
- pattern check: FAIL。
- first bad sample: 128。
- 前 128 个 sample 连续，例如 `0x8380..0x83ff`。
- sample 128 处期望 `0x8400`，实际观察到 `0x8411`，后续又呈局部连续。
- partial callback 统计: count 33, min 4025 bytes, max 4032 bytes。
- `bytes_observed=133049`，最终读取 `captured_bytes=131072`。

随后用直接 PARLIO raw debug 路径复查低频 counter16:

```text
python3 code/hbprobe/tools/hb_la_parlio_raw_debug.py \
  --sample-rate-hz 1000000 \
  --samples 4096 \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --pattern counter16 \
  --discard-samples 128 \
  --raw-output /tmp/parlio_raw_counter16_recheck.bin \
  --json-output /tmp/parlio_raw_counter16_recheck.json
```

结果:

- direct PARLIO raw capture 得到 `1056/4096` samples。
- `bad_edges=0`。
- 说明静态线序和直接 PARLIO 低频输入在短窗口内仍然是连续的。

## 当前判断

已确认:

- 静态物理连线无明显错误。
- 直接 PARLIO raw debug 在 1 MHz 短窗口 counter16 下连续。
- BitScrambler verify 路径里的 dynamic channel map 解析为 identity，host 端 map check 通过。

未确认:

- BitScrambler 输出在 sample 128 附近出现跳变的根因。
- 该异常是独立验证路径的 BitScrambler 程序、PARLIO partial RX/EOF 边界、启动顺序、host 解码假设，还是历史 dd25c1b pair-byte 相位问题。

重要限制:

- 本轮没有使用 raw byte offset 1。
- 本轮没有做 pair rotate。
- 本轮没有把历史报告中的 offset/rotate 现象当成修复。
- 在根因确认前，不应对异常数据做自动旋转、补偿或预处理。

## 未完成计划事项

1. 使用 BitScrambler verify 路径跑 `static16` 固定模式。
   - 目的: 排除 counter16 跳变与计数边沿/SI 的耦合。
   - 要求: host 端仍从 offset 0 直接解析，不做补偿。

2. 使用 BitScrambler verify 路径跑小样本 counter16。
   - 建议样本数: 128、256、512、1024。
   - 目的: 确认 sample 128 是否是固定边界。
   - 要求: 只定位边界，不修正数据。

3. 对比 standalone `hb_la_bs_verify.c` 的动态 mux 表与 dd25c1b 附近已验证过的 hbprobe 版本。
   - 目的: 确认当前动态 BitScrambler 生成是否与 6 月 23 日前已测通的逻辑一致。
   - 要求: 先做 mux 表/程序字节对照报告，未经人工确认不修改生产路径。

4. 对比 standalone verify 路径与重构前 PARLIO RX 操作顺序。
   - 重点: delimiter start、`parlio_rx_unit_receive()` 调用顺序、partial RX 设置、EOF 长度。
   - 目的: 判断 sample 128 跳变是否来自独立验证路径的接收边界。

5. 在低频通过后，再测试非 identity channel map。
   - 目的: 验证 enabled/raw mask 自动打包到 logical lane 的逻辑。
   - 要求: encoder 不参与验证。

6. 低频 identity 和非 identity 都通过后，再升到 40 MHz。
   - 目的: 分离功能正确性与 SI/时序裕量问题。
   - 如果 40 MHz 才失败，再进入采样边沿、TX drive strength、布线和 SI 方向诊断。

7. BitScrambler 验证通过后，再恢复 LA encoder pipeline 优化。
   - 目标链路仍是 `PARLIO RX -> BitScrambler -> 5 raw sample blocks -> dual worker -> DMA2D to PSRAM`。
   - encoder 只处理已经使能的 logical pair，不处理物理通道映射。

## 提交范围说明

本次提交只应包含独立验证路径、USB request glue、host debug 工具与本报告。

工作区中仍存在其他未完成实验性变更，例如生产路径 `hb_la_input.c`、通用 host CLI 和 PPA sweep benchmark。它们不是本轮 BitScrambler 独立验证的必要条件，不应与本报告混合提交，除非后续人工确认需要纳入。
