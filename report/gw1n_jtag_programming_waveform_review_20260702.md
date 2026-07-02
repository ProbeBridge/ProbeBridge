# GW1N-LV4 JTAG 烧录波形与 OpenOCD 对齐报告

日期：2026-07-02

## 结论

1. 官方 flash 抓波不是 SRAM normal JTAG，也不是 SRAM JTAG1149。它是 embedded flash 专用 Gowin 私有 JTAG 流程：
   - erase：`0x75` + 32-bit DR；
   - program：重复 `0x15 -> 0x71 -> D32x65`，按页/块批处理；
   - verify/read：`0x73` + 起始地址 D32 + 大量 D52 readback。
2. SRAM 官方工具抓波有两类：
   - normal SRAM：`0x17` + 单个长 DR；
   - SRAM JTAG1149：`0x3B` + 750 个 2296-bit DR，并带 `0x0A` usercode、`0x08` write done。
3. 当前 OpenOCD/HBProbe 的 normal SRAM 非数据阶段已经和官方 normal SRAM 抓波基本对齐：`0x3A/0x00/IDCODE/STATUS` 前导、两次 SRAM erase、`0x15/0x12/0x17`、`0x3A/0x02/0x13/0x41/0x41` 收尾。
4. 重新上电前的失败不是 USB/JTAG 传输未完成。OpenOCD 已完整发送当前 `.fs` 的 221,368 bytes / 1,770,944 bits，但 FPGA status 为 `0x11421`，按 TN653 Table 2-8 解码为：
   - CRC Error = 1；
   - Memory Erase = 1；
   - Non-JTAG configuration active = 1；
   - Gowin VLD = 1；
   - POR = 1；
   - DONE/READY = 0。
5. `0x11421` 是失败后的 CRC Error 锁存状态。即使复放从官方 normal 抓波提取的 221,441-byte 长 DR，也仍然从初始状态读到 `0x11421`，并最终失败。`Reprogram 0x3C + Noop 0x02` 诊断也没有清除该状态。
6. FPGA 重新上电后初始状态恢复为 usercode `0x9124`、status `0x1f020`。随后当前 OpenOCD normal SRAM 流程成功配置当前 `.fs`，最终 usercode `0x980e`、status `0x1f020`、OpenOCD exit 0。
7. 过程中发现并修复了一个 OpenOCD usercode parser bug：旧逻辑从整个 `.fs` 搜索 `0x0A`，会误命中配置数据中的 `8a00000020000082`；现在只在 `0x3B` 配置数据段之后的 trailer 搜索 usercode。

因此，SRAM 写入/校验/配置路径已经通过当前板级验证。后续不应在 OpenOCD 中加入绕过 CRC 错误的 workaround；如果初始 status 已经是 `0x11421`，应明确提示需要 FPGA 硬复位/重新上电。

## 文档与官方工具波形对照

### TN653 SRAM normal 文档

TN653 2.2.6 描述的 SRAM configuration 主流程是：

`IDCODE(optional) -> 0x15 ConfigEnable -> 0x17 Transfer Configuration Data -> bitstream MSB -> 0x3A ConfigDisable -> 0x02 Noop`

官方工具 normal SRAM 抓波实际为：

`0x3A -> 0x00 -> 0x11 D56 -> 0x41 D56 -> 0x3A -> 0x00 -> 0x41 D56 -> 0x11 -> erase pass 1 -> erase pass 2 -> 0x41 D56 -> 0x15 -> 0x12 -> 0x17 D1771528 -> 0x3A -> 0x02 -> 0x13 D56 -> 0x41 D56 -> 0x41 D56`

差异：成熟工具在文档主流程外增加了 JTAG1149 preamble、状态读取、两次 SRAM erase 和最终 usercode/status 读取。

### TN653 embedded flash 文档

TN653 2.2.8/2.2.9/2.2.10 与官方工具抓波的大类一致：

- erase internal flash：`0x75` + 32-bit DR；
- program internal flash：`0x71`，每 X-page 由地址和 64 个 4-byte Y-page 组成；
- read/verify internal flash：`0x73`，先发起始地址，再自动递增读取。

官方工具实际波形更具体：

- `gw1n4b_embedded_flash_erase`：包含 `0x75`，DR 长度分布 `{32:1, 56:10}`；
- `gw1n4b_embedded_flash_erase_program`：`0x71:865`，DR 长度 `{32:56226, 56:13}`，尾部可见 `0x15 -> 0x71 -> D32x65` 重复；
- `gw1n4b_embedded_flash_erase_program_verify`：在 program 后增加 `0x73`，DR 长度 `{32:56227, 52:30407, 56:10}`。

### SUG502 程序选项

SUG502 Table 3-1 将 “SRAM Program” 与 “SRAM program JTAG 1149” 分开。JTAG1149 模式描述为 pure data mode，不支持 CRC、加密或压缩 bitstream。官方工具波形也确认这两种 SRAM 路径不同，不能把 flash 波形或 JTAG1149 波形套到 normal SRAM 上。

### TCK 范围

TN653 Table 2-5 给出的 internal flash JTAG TCK 要求：

- GW1N(R)-2/4：2 MHz 到 5 MHz；
- GW1N(R)-2B/4B/9、GW1NZ-1、GW1NS(E)-2(C)：1 MHz 到 5 MHz。

当前 2 MHz 处在要求范围内。之前 20 MHz 逻辑分析仪抓波只是采样率，不是目标 TCK。

## 当前验证记录

### 官方抓波统计

- `capture/gw1n4b_sram_program.jtag_tdi.txt`
  - IR：`0x17:1`
  - DR：`D1771528` 一个长 DR，另有 7 个 D56；
  - TDO 状态序列：`0x1100381b, 0x1f020, 0x1f020, 0x19020, 0x9124, 0x1f020, 0x1f020`。
- `capture/gw1n4b_sram_jtag1149_program.jtag_tdi.txt`
  - IR：`0x3B:1, 0x0A:1, 0x08:1`
  - DR：`D2296x750`，另有 D32 和 9 个 D56。
- 失败状态下的当前 HBProbe normal SRAM 抓波：
  - `capture/gw1n_jtag/hbprobe_gw1n_sram_normal_full_20260702_181442.sr`
  - 解码后为 `D1770944`，与当前 `.fs` 非注释 bit 数一致；
  - TDO 状态序列：`0x1100381b, 0x11421, 0x11421, 0x11421, 0x9124, 0x11421, 0x11421`。
- 重新上电并修复 usercode parser 后的成功抓波：
  - `capture/gw1n_jtag/hbprobe_gw1n_sram_success_20m_20260702_182751.sr`
  - sigrok JTAG decode：`D1770944`，IR 序列为 normal SRAM 的 `0x17` 单长 DR 路径；
  - TDO 状态序列：`0x1100381b, 0x1f020, 0x1f020, 0x19020, 0x980e, 0x1f020, 0x1f020`；
  - OpenOCD exit 0。

### `.fs` 与官方抓波的数据长度

当前 `G:/agent_test_project/gw1nlv4qn88_frontend/impl/pnr/*.fs` 全部为：

- 1,770,944 bits；
- 221,368 bytes；
- usercode 搜索结果主要为 `0x980e` 或无 usercode 命中。

官方 normal SRAM 抓波长 DR 为：

- 1,771,528 bits；
- 221,441 bytes；
- 最终 usercode `0x9124`。

本机没有找到与官方 normal 抓波长度/usercode 完全匹配的 `.fs`。因此官方 normal 抓波可用于流程/时序对照，但不能作为当前 `.fs` 内容对照。

## 已完成代码修正

### OpenOCD CMSIS-DAP host driver

1. 修正 HBProbe 2048-byte packet 下 OpenOCD host 静态 `queued_seq_buf[1024]` 越界风险：
   - 原逻辑用 `packet_usable_size - 3` 作为聚合上限；
   - HBProbe DAP packet size 为 2048 时，host 可能写越界并崩溃；
   - 现在将 JTAG sequence 聚合 payload 限制为 508 bytes。
2. 避免聚合到 255 个 JTAG sequence / 512-byte 满包边界：
   - 诊断中 `runtest 300000` 曾触发 `CMD_DAP_JTAG_SEQ failed ... queued_seq_count=255 queued_seq_buf_end=510`；
   - 现在在 254 个 sequence 前 flush。
3. 增强 `CMD_DAP_JTAG_SEQ` 失败日志，打印 command length、sequence count、payload length 和 response bytes。

### OpenOCD Gowin PLD driver

1. SRAM normal 流程对齐官方 normal SRAM 抓波：
   - 使用 `0x17` 单长 DR；
   - 前后加入官方工具实际使用的 preamble/status/erase/usercode/status 读取流程。
2. 增加 TN653 status bit 解码日志：
   - CRC Error、Bad Command、ID Verify Failed、Timeout；
   - Memory Erase、Preamble、System Edit、Non-JTAG active；
   - Valid、Done、Security、Ready、POR。
3. 最终失败时优先报告 status error bits，不再只报 DONE/READY/POR 不满足。
4. 修正 `.fs` usercode 解析：先定位 `0x3B` write-data segment，按 GW1N-4 295-byte CRC frame 计算 trailer offset，只在 trailer 中搜索 `0x0A` usercode，避免命中配置数据。

## 未清理项

`src/pld/gowin.c` 仍有若干未使用的实验 helper，例如 JTAG1149 分段相关 helper、旧的 enable/disable polling helper。按之前约定，未使用分支/函数如果要移除，需要人工确认；本次没有自行删除。

## 下一步计划

1. 实现 embedded flash erase/program/verify，按官方工具实际波形优先，而不是只按 TN653 简化流程。
2. flash 路径应使用 embedded flash 专用 `0x75/0x71/0x73` 流程，不要复用 SRAM normal 或 SRAM JTAG1149 流程。
3. CLI 在开始烧录前读取 status；如果发现 CRC Error 锁存，例如 `0x11421`，应直接报告并要求硬复位/重新上电，不自动插入 workaround。
4. 清理 `src/pld/gowin.c` 中未使用的旧实验 helper 前需要人工确认。
