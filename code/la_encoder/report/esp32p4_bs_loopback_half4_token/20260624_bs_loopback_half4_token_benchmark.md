# ESP32-P4 bs_loopback_half4_token benchmark

Date: 2026-06-24

## 目标

在独立 route 中验证：

- Bitscrambler RAM-to-RAM 两 pass 生成 half4 布局：
  - half0: pair0..pair3
  - half1: pair4..pair7
- token/mix encoder 不再调用旧的 `load_pair_word` gather，而是直接从 half4 布局取 `2ch*4s` 的 64-bit pair word，生成 RAW/RUN token stream。
- 统计 1s 数据量下的 encoder-only 与 half4 repack + token encoder pipeline 总耗时。

## 代码

- Route code: `code/la_encoder/esp32p4_pair_word_bench/main/bs_loopback_half4_token/`
- Active CMake route: `bs_loopback_half4_token/bs_loopback_half4_token_benchmark.c`
- Bitscrambler programs:
  - `bs_half0_16ch_4s_half4.bsasm`
  - `bs_half1_16ch_4s_half4.bsasm`

## 测试配置

- Board: ESP32-P4, CPU 360 MHz
- Build: ESP-IDF, component `main` uses `-O3`
- Flash port: COM23
- Input: `random16`, seed `0x12345678`
- Test duration: 1s equivalent
- Frame count: 2481
- DMA block bytes: 32256
- Groups per block: 4032
- Samples per block: 16128
- Bitscrambler input bytes: 32264, includes 8-byte guard
- half4 valid bytes per half: 16128
- half4 stride per half: 16192
- half4 output block bytes: 32384

## 命令

```powershell
python .\flash_pair_word_bench.py --build-only
python .\flash_pair_word_bench.py -p COM23
```

串口日志通过 pyserial 打开 COM23、复位后捕获。

## 结果

功能校验：

- `complete_encode=ok`
- `complete_pipeline=ok`
- token decode 与 half4 expected 对比通过
- pipeline 最后一个 block 的 half4 valid bytes 与 expected 对比通过

最终优化版结果：

| Case | total_us | avg ns/block | encode_us | avg encode ns/block | avg token ns/pair_word | verify |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| half4 token encode-only | 1,568,355 | 632,146 | 1,568,355 | 632,146 | 156 | ok |
| half4 repack + token pipeline | 1,579,783 | 636,752 | 1,564,553 | 630,613 | 156 | ok |

2026-06-24 复测恢复版：

- encode-only: 1,568,368 us total, 632,151 ns/block, verify ok
- pipeline: 1,579,704 us total, 636,720 ns/block, verify ok
- pipeline encoder: 1,564,469 us total, 630,580 ns/block
- BS run: 594,534 us total, 119,817 ns/pass

Pipeline producer:

- Frames: 2481
- Bitscrambler pass count: 4962 (`2481 blocks * 2 passes/block`)
- Bitscrambler program time: 53,921 us
- Bitscrambler run time: 594,547 us
- Avg BS run ns/pass: 119,820
- Two-pass BS run cost per block: about 239,640 ns
- Program+run cost per block: about 261.5 us
- Last bytes written: h0=16129, h1=16129

Token stats:

- Last encoded len: 32272 bytes/block
- Total bytes written by encoder: 80,066,832
- Tokens: 19,848
- RAW tokens: 19,848
- RUN tokens: 0
- RAW words: 10,003,392
- RUN words: 0

## 优化记录

初版 half4 token encoder 直接版结果：

- encode-only: 1,973,995 us total, 795,644 ns/block
- pipeline: 1,977,543 us total, 797,074 ns/block

随后做了通用 lookahead 优化：

- run 检测发现的第一个不同 word 直接作为 raw-span 后继 word 使用。
- raw span 内每推进一个 word，只新增读取一个后继 word。
- 避免了 run 检测和 raw emit 对同一 pair word 的重复 load。

收益：

- encode-only 从 795.644 us/block 降到 632.146 us/block，约 20.5%。
- pipeline 从 797.074 us/block 降到 636.752 us/block，约 20.1%。

## 结论

- 两 pass Bitscrambler half4 repack 在 pipeline 中可以被 encoder 覆盖；当前瓶颈是 half4 布局下逐 pair 取 word 并写 token。
- 当前 high-entropy random16 输入下全部为 RAW token，因此 measured path 是最重的 RAW 写出路径。
- half4 route 虽然减少了 Bitscrambler 重排次数，但 encoder 直接从 half4 取 pair word 的 CPU 成本仍高于之前的 half4 load-only 下限。

下一步优化空间：

- 4-lane batch 方向已经验证为负收益，原因见下方尝试记录。
- 当前更值得看的是 direct half4 load 本身的指令级优化：减少 8 次 byte load/shift/or 的调度开销，或用更适合 P4 的非对齐/宽 load 组合。
- 针对 RAW span 做按 span 的 capacity check 和 header patch，减少 per-word branch。
- 若目标是 single-core，继续压 Bitscrambler run time 收益较小；encoder direct load/write path 才是主要瓶颈。

## 4-lane batch 尝试记录

2026-06-24 对 4-lane batch 方案做了两种实现并上板测试，均没有超过当前 lookahead direct path，因此代码中未保留这些分支。

尝试 1：4-lane per-symbol FSM

- 实现：每 half 使用 `load_half4_words()` 一次取 4 个 lane，各 lane 维护 pending/raw/run 状态机；每 lane 写入 stage 内固定 scratch 区，最后 compact 成 pair 顺序。
- 功能：verify ok。
- 结果：
  - encode-only: 2,073,590 us total, 835,787 ns/block
  - pipeline: 2,092,136 us total, 843,263 ns/block
- 结论：per-symbol 状态机分支和 scratch compact 成本超过了减少 half4 load 的收益。

尝试 2：batch gather 到 pair-major scratch + contiguous token encoder

- 实现：每 half 使用 `load_half4_words()` gather 到 stage 尾部的 4 条连续 pair-word scratch；无 run lane 直接发一个 RAW token，有 run lane 走 `la_pair_word_encode_token_mixed_contiguous()`。
- 功能：verify ok。
- 结果：
  - encode-only: 1,625,774 us total, 655,289 ns/block
  - pipeline: 1,648,351 us total, 664,389 ns/block
- 结论：比 per-symbol FSM 明显好，但仍慢于当前 lookahead direct path 的约 636.7 us/block；batch gather 增加的写 scratch 和后续 copy/encode 仍然抵消了 load 侧收益。

当前保留方案：逐 pair direct half4 load + lookahead raw span。

## Direct load 指令级优化

2026-06-24 继续对当前保留方案的 hot path 做了小步优化：

- 新增 `load_half4_pair_word_ptr()`，只接受已定位到 lane 的 `pair_base + word_stride` 指针。
- `encode_half4_pair_token_mixed()` 在 pair 开头预计算 `half/lane/pair_base`，避免每次 load 都重新计算 pair 所属 half 和 lane。
- run 扫描内把 `word_p + run * stride` 改为 `run_p += stride` 指针递增。
- 给 hot-path encoder 输入/输出指针加 `restrict`，减少别名保守性。

结果：

- encode-only: 1,568,015 us total, 632,009 ns/block, verify ok
- pipeline: 1,579,706 us total, 636,721 ns/block, verify ok
- pipeline encoder: 1,564,456 us total, 630,574 ns/block
- BS run: 594,327 us total, 119,775 ns/pass

结论：

- 这个改动与恢复版 `636,720 ns/block` 基本持平，属于测量噪声内的中性优化。
- 说明编译器对原来的 pair 地址计算已经优化得较好，当前瓶颈主要不是 pair/lane 地址计算。
- 更可能有收益的下一步是 RAW span 快路径，或针对 `load_half4_pair_word_ptr()` 的手写/内联汇编级 pack。
