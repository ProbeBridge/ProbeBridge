# OpenOCD hbprobe MEM-AP Block Fast Path Upstreamability Note

Date: 2026-06-17

## Goal

Evaluate whether the HBProbe fast SWD memory block path can be shaped as an OpenOCD-upstreamable change, instead of a purely private adapter hack.

## Change

The first implementation added `swd_driver.mem_block(read, address, words, buffer)`. That worked for HBProbe but encoded an AP0-only assumption in a generic SWD interface.

The follow-up change in `G:\daplink_hs\openocd-hb` replaces it with:

```c
int (*mem_ap_block)(struct adiv5_ap *ap, bool read, target_addr_t address,
        uint32_t size, uint32_t count, bool addrinc, uint8_t *buffer);
```

This makes the generic interface describe the real operation: a MEM-AP block transfer with AP context, access size, count, and addressing mode. HBProbe still returns `ERROR_NOT_IMPLEMENTED` unless the request is the currently supported case:

- AP number: 0
- size: 32-bit
- address increment: enabled
- address: 32-bit

The ADIv5 generic layer only calls this optional hook after flushing pending queued operations, and falls back to the normal OpenOCD path when the hook returns `ERROR_NOT_IMPLEMENTED`.

## Upstream Assessment

This version is more likely to be acceptable upstream than the earlier AP0-specific hook because:

- The generic hook exposes `struct adiv5_ap *ap` and does not hide AP selection semantics.
- Unsupported APs, widths, or addressing modes cleanly fall back to the existing queue path.
- The change is optional; adapters that do not implement the hook are unaffected.
- The target/MEM-AP layer still owns the decision of when a memory block operation is eligible.

Remaining upstream risks:

- OpenOCD maintainers may prefer a hook in a DAP/AP operation table rather than `struct swd_driver`.
- The hook is SWD-only today; JTAG adapters with similar bulk capability would need a transport-neutral abstraction.
- The current HBProbe firmware command is 32-bit/AP0-specific, so it demonstrates the hook but does not yet implement the full generic contract.

## Verification

OpenOCD build:

```text
cd /g/daplink_hs/openocd-hb
env PATH=/mingw64/bin:/usr/bin:/bin make -j4
```

Result: build passed.

L452 SRAM smoke test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x2000 --work-dir skill\l452_hbprobe_fast_mem_20260617\upstreamable_mem_ap_block_smoke --timeout 60 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.020853 write_MBps=0.393
read_s=0.019485 read_MBps=0.420
verify_ok=True
```

Artifacts:

- `skill/l452_hbprobe_fast_mem_20260617/upstreamable_mem_ap_block_smoke/result.json`
- `skill/l452_hbprobe_fast_mem_20260617/upstreamable_mem_ap_block_smoke/openocd_ram_rw.log`

## Next Step

For maximum upstream acceptance, split the work into two logical patches:

1. Generic OpenOCD patch: optional ADIv5 MEM-AP block hook with conservative fallback.
2. HBProbe adapter patch: implementation of the hook using the HBProbe vendor command.

Performance work should then move to a larger HBProbe bulk/multi-packet command. That should remain adapter-specific and should not require another generic OpenOCD API change unless it needs a transport-neutral streaming MEM-AP abstraction.

## Review Branch Split

The OpenOCD work was split onto branch:

```text
G:\daplink_hs\openocd-hb
branch: hbprobe-mem-ap-block-review
```

Review commits:

```text
e9590cdb6 adi_v5: add optional MEM-AP block transfer hook
e147ea96f hbprobe: implement MEM-AP block transfer hook
```

The earlier `master` experimental commits are still present, but this branch is the cleaner review series.

Split-branch build:

```text
cd /g/daplink_hs/openocd-hb
env PATH=/mingw64/bin:/usr/bin:/bin make -j4
```

Result: build passed.

Split-branch L452 SRAM smoke test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x2000 --work-dir skill\l452_hbprobe_fast_mem_20260617\review_split_mem_ap_block_smoke --timeout 60 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.016462 write_MBps=0.498
read_s=0.018428 read_MBps=0.445
verify_ok=True
```

Artifacts:

- `skill/l452_hbprobe_fast_mem_20260617/review_split_mem_ap_block_smoke/result.json`
- `skill/l452_hbprobe_fast_mem_20260617/review_split_mem_ap_block_smoke/openocd_ram_rw.log`

## 2048-Byte DAP Packet Expansion

Before implementing a separate multi-packet streaming protocol, the existing packet path was checked. The firmware already advertises `DAP_PACKET_SIZE = 2048`, but the HBProbe OpenOCD adapter and Vendor14 memory block limits were still sized for 512-byte packets:

- OpenOCD private `HBPROBE_DAP_PACKET_SIZE`: `512 -> 2048`
- Firmware/Python/OpenOCD Vendor14 block words: `96 -> 480`

This keeps the existing CMSIS-DAP single-command model and reduces USB round trips by about 5x for OpenOCD MEM-AP block transfers. The 480-word limit is conservative:

- write request: `1 + 12 + 480 * 4 = 1933 bytes`
- read response: `1 + 100-byte result + 480 * 4 = 2021 bytes`

Python tool fix:

- Normal DAP commands still read 512 bytes.
- `swd-mem-block` read commands now request `1 + result + payload` bytes.
- A short DAP IN drain was added before scripted `dap_swd_init()` because one failed 2048-byte small-command experiment left stale DAP responses queued on the bulk IN endpoint.

Firmware build/flash:

```text
idf.py -C code\hbprobe build
idf.py -C code\hbprobe -p COM23 flash
```

Result: build and flash passed.

Direct Vendor14 480-word test:

```text
python -B code\hbprobe\tools\hbprobe_bulk.py swd-mem-block --mode dedicated --clock-khz 10000 --mem-mode rw --address 0x20000000 --words 480 --timeout-ms 10000
```

Result:

```text
write_us=2607 write_MBps=0.736
read_us=3172 read_MBps=0.605
data_len=1920
verify=OK words=480
```

OpenOCD 32KB SRAM test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x8000 --work-dir skill\l452_hbprobe_fast_mem_20260617\packet2048_32k_retry --timeout 60 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.055345 write_MBps=0.592
read_s=0.060221 read_MBps=0.544
verify_ok=True
```

OpenOCD 128KB SRAM test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x20000 --work-dir skill\l452_hbprobe_fast_mem_20260617\packet2048_128k --timeout 120 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.207280 write_MBps=0.632
read_s=0.246335 read_MBps=0.532
verify_ok=True
```

Notes:

- A parallel 32KB/128KB run produced one `LIBUSB_ERROR_ACCESS` because two OpenOCD processes tried to claim the same HBProbe interface. The serial 32KB retry passed.
- This is not yet true multi-packet streaming. It removes the avoidable 512-byte host-side cap first. The remaining bottleneck is still one synchronous host request per 480 target words.

Next step:

Implement a real HBProbe adapter-specific streaming command only after this 2048-byte single-packet path is committed. The streaming design should keep the generic OpenOCD MEM-AP hook unchanged and only replace the HBProbe adapter transport behind it.

## Vendor15 Raw 4KB MEM-AP Block

The next controlled step was a raw 4KB command on the same CMSIS-DAP bulk endpoint:

- Firmware command: `ID_DAP_Vendor15` / `0x8f`
- Request layout: `[0x8f, mode u8, rsv u8, rsv u8, address u32, words u32, payload...]`
- Response layout: `[0x8f, hbprobe_swd_mem_bench_result_t, optional read payload]`
- Raw block limit: `998` 32-bit words, so the largest read response is `1 + 100 + 998 * 4 = 4093` bytes.
- Vendor14 remains unchanged at `480` words for compatibility.
- OpenOCD generic `swd_driver.mem_ap_block` remains unchanged; only the HBProbe adapter chooses Vendor15 when a chunk is larger than 480 words.

This is still not a multi-packet asynchronous streaming protocol. It is a larger raw single-command transport that bypasses the DAP queue path in firmware and lets OpenOCD use close to one 4KB USB packet per MEM-AP chunk.

Firmware/Python build checks:

```text
python ast.parse(code\hbprobe\tools\hbprobe_bulk.py): passed
idf.py -C code\hbprobe build: passed
idf.py -C code\hbprobe -p COM23 flash: passed
```

OpenOCD build:

```text
cd /g/daplink_hs/openocd-hb
env PATH=/mingw64/bin:/usr/bin:/bin make -j4
```

Result: build passed.

Direct Vendor15 998-word test:

```text
python -B code\hbprobe\tools\hbprobe_bulk.py swd-mem-raw-block --mode dedicated --clock-khz 10000 --mem-mode rw --address 0x20000000 --words 998 --timeout-ms 10000
```

Result:

```text
write_us=5417 write_MBps=0.737
read_us=6537 read_MBps=0.611
data_len=3992
verify=OK words=998
```

OpenOCD 32KB SRAM test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x8000 --work-dir skill\l452_hbprobe_fast_mem_20260617\raw4096_32k --timeout 60 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.054014 write_MBps=0.607
read_s=0.059268 read_MBps=0.553
verify_ok=True
```

OpenOCD 128KB SRAM test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x20000 --work-dir skill\l452_hbprobe_fast_mem_20260617\raw4096_128k --timeout 120 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.193199 write_MBps=0.678
read_s=0.236880 read_MBps=0.553
verify_ok=True
```

Comparison against the previous 2048-byte Vendor14 path:

| Test | Vendor14 2048B | Vendor15 raw 4KB | Change |
|---|---:|---:|---:|
| 32KB write | 0.592 MB/s | 0.607 MB/s | +2.5% |
| 32KB read | 0.544 MB/s | 0.553 MB/s | +1.7% |
| 128KB write | 0.632 MB/s | 0.678 MB/s | +7.3% |
| 128KB read | 0.532 MB/s | 0.553 MB/s | +3.9% |

Conclusion:

- The raw 4KB path is stable and slightly faster.
- The small gain confirms that USB packet/queue overhead is no longer the dominant bottleneck at 10MHz dedicated-IO SWD.
- The next performance work should target target-side SWD/AP transfer cost: reduce per-word AP DRW overhead, batch AP operations inside firmware, and profile the AP auto-increment loop rather than only increasing USB chunk size.

## Vendor15 MEM-AP Fast Loop Experiment

The first MEM-AP inner-loop optimization was implemented only for Vendor15 raw 4KB blocks. Vendor14 and normal CMSIS-DAP paths remain on the original helper.

Code change:

- Add `hbprobe_swd_mem_transfer_fast_once()` for the Vendor15 payload path.
- The OK fast path calls `SWD_Transfer()` once and updates ACK counters inline.
- WAIT/FAULT/error still use the existing retry behavior and statistics.
- Raw write payload uses aligned `uint32_t` loads from the 12-byte Vendor15 header layout.
- Raw read payload still uses byte-wise little-endian stores because the response payload starts at byte offset `1 + sizeof(result) = 101`, which is not 4-byte aligned.

A more aggressive no-idle experiment was also tried, where the dedicated-IO fast transfer skipped the final forced SWDIO-high restore between back-to-back transfers. It did not improve throughput and was reverted to avoid changing normal SWD idle-line behavior.

Build/flash:

```text
idf.py -C code\hbprobe build
idf.py -C code\hbprobe -p COM23 flash
```

Result: build and flash passed.

Direct Vendor15 998-word final test:

```text
python -B code\hbprobe\tools\hbprobe_bulk.py swd-mem-raw-block --mode dedicated --clock-khz 10000 --mem-mode rw --address 0x20000000 --words 998 --timeout-ms 10000
```

Result:

```text
write_us=5333 write_MBps=0.749
read_us=6215 read_MBps=0.642
verify=OK words=998
write ack ok/wait=1018/12
read ack ok/wait=1018/706
```

Direct-frequency sweep on the final/experimental path:

| Requested SWD | Write MB/s | Read MB/s | Write WAIT | Read WAIT | Note |
|---:|---:|---:|---:|---:|---|
| 5MHz | 0.599 | 0.407 | 8 | 8 | Very few WAITs, slower due to bit time |
| 8MHz | 0.705 | 0.581 | 12 | 782 | Read starts WAIT-heavy |
| 10MHz | 0.749 | 0.642 | 12 | 706 | Best final direct sample |
| 12MHz | 0.749 | 0.608 | 12 | 870 | Throughput plateau |
| 16MHz | 0.751 | 0.609 | 12 | 882 | Throughput plateau |
| 20MHz | 0.753 | 0.605 | 12 | 890 | Throughput plateau |

The plateau above 10MHz means the current dedicated-IO no-delay path is already at its configured timing floor; increasing `--clock-khz` no longer materially shortens the measured transfer. Read also becomes dominated by target/AP WAIT retries.

OpenOCD 128KB final test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x20000 --work-dir skill\l452_hbprobe_fast_mem_20260617\raw4096_fastloop_final_128k --timeout 120 --no-reset
```

Result:

```text
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.194201 write_MBps=0.675
read_s=0.247371 read_MBps=0.530
verify_ok=True
```

Comparison:

| Path | Direct write | Direct read | OpenOCD 128KB write | OpenOCD 128KB read |
|---|---:|---:|---:|---:|
| Raw 4KB baseline | 0.737 MB/s | 0.611 MB/s | 0.678 MB/s | 0.553 MB/s |
| Vendor15 fast loop final | 0.749 MB/s | 0.642 MB/s | 0.675 MB/s | 0.530 MB/s |

Conclusion:

- The fast-loop change is stable and slightly improves direct Vendor15 command timing.
- It does not improve OpenOCD end-to-end throughput, so the previous 710-1600ns gap is not primarily caused by the small C wrapper around `SWD_Transfer()`.
- Read performance is strongly affected by AP WAITs at and above 8-10MHz.
- Further work should move to waveform-backed SWD bit-kernel changes and MEM-AP read pipeline strategy, not more USB packet or wrapper changes.

Next step:

Measure one Vendor15 raw read block with LA markers around request, ACK, data, parity, and WAIT retries. The specific question is whether the 710-1600ns inter-transfer gap is inside `SWD_TransferFastNoDelay()` final/initial GPIO writes, AP WAIT retry handling, or the caller loop.

## Vendor15 Marker Profile and Hot OK Inline Follow-up

Goal:

- Measure the remaining per-`SWD_Transfer` gaps with GPIO markers.
- Avoid shipping marker overhead in the normal Vendor15 raw block path.
- Reduce caller-side overhead in the raw MEM-AP payload loop without changing normal CMSIS-DAP transfer semantics.

Marker implementation:

- `GPIO32` / LA `CH3`: transfer envelope, high for one `SWD_TransferFast*()` call.
- `GPIO33` / LA `CH4`: stage marker inside transfer.
- Marker hooks are present in `SWD_TransferFastDelay()` and `SWD_TransferFastNoDelay()`.
- Marker profile is compiled off by default through `HBPROBE_SWD_MEM_BLOCK_MARKER_PROFILE = 0`, because the GPIO marker writes materially reduce throughput.

Saved waveform evidence from the marker-enabled debug build:

```text
skill\captures\swd_v15_marker_read_20260617\swd_v15_marker_read_10m_fastdelay_ch3_20260617_165909.sr
skill\captures\swd_v15_marker_read_20260617\swd_v15_marker_read_10m_fastdelay_ch3_20260617_165909.dsl
skill\captures\swd_v15_marker_read_20260617\swd_v15_marker_read_10m_fastdelay_ch3_20260617_165909.stage_ch4.txt
skill\captures\swd_v15_marker_read_20260617\swd_v15_marker_write_10m_fastdelay_ch3_20260617_170008.sr
skill\captures\swd_v15_marker_read_20260617\swd_v15_marker_write_10m_fastdelay_ch3_20260617_170008.dsl
skill\captures\swd_v15_marker_read_20260617\swd_v15_marker_write_10m_fastdelay_ch3_20260617_170008.stage_ch4.txt
```

Read marker summary:

```text
transfer_width median = 5954 ns
transfer_gap median = 922 ns
request_or_reqack_width median = 626 ns
ack_unpack_or_data_prep_width median = 326 ns
ack_unpack_or_data_prep_next_swclk_gap median = 1288 ns
phase_data_period median = 100 ns
phase_turnaround_out_high median = 1890 ns
```

Write marker summary:

```text
transfer_width median = 6028 ns
transfer_gap median = 898 ns
request_or_reqack_width median = 626 ns
ack_unpack_or_data_prep_width median = 302 ns
ack_unpack_or_data_prep_next_swclk_gap median = 1262 ns
phase_data_period median = 102 ns
phase_turnaround_out_high median = 1804 ns
```

Important observation:

- The 10MHz SWD data phase itself is near the requested bit period (`~100ns`).
- The large remaining costs are around phase transitions and between `SWD_Transfer` calls.
- GPIO marker writes are intrusive: with marker enabled, direct 998-word raw block throughput drops to roughly write `0.56 MB/s`, read `0.55 MB/s`.

Failed fresh capture note:

- A fresh post-inline capture was attempted and the stimulus completed, but `sigrok-cli` failed to save `.sr` with `output/srzip: Renaming temporary file failed: Permission denied`.
- Root cause in this environment: Python/sigrok temporary-file cleanup/rename is blocked for generated temp names under the current sandbox. The command still executed and benchmark output was valid, but no new `.sr`/`.dsl` artifact was produced.
- The current report therefore uses the previously saved marker waveforms above for timing evidence.

Code follow-up:

- Added `hbprobe_swd_mem_transfer_fast_hot()` for the Vendor15 raw payload loop.
- ACK OK hot path:
  - calls `SWD_Transfer()` once,
  - records `last_ack` / `last_data`,
  - accumulates `ok_count` locally,
  - avoids writing the full result counter set for every successful word.
- WAIT/FAULT/error path falls back to `hbprobe_swd_mem_transfer_fast_retry()` and preserves retry behavior.
- First build showed this helper was not inlined; disassembly still had `jalr hbprobe_swd_mem_transfer_fast_hot` in the payload loop.
- After adding `always_inline`, disassembly confirmed the helper body is inlined. The remaining hot call is the required `SWD_Transfer()` call; non-OK ACKs branch to `hbprobe_swd_mem_transfer_fast_retry()`.

Final no-marker direct Vendor15 tests:

```text
python -B code\hbprobe\tools\hbprobe_bulk.py swd-mem-raw-block --mode dedicated --clock-khz 10000 --mem-mode write --address 0x20000000 --words 998 --pattern-seed 0x12345678
write_us=5240 write_MBps=0.762
ack ok/wait/fault/error/protocol=1018/11/0/0/0
```

```text
python -B code\hbprobe\tools\hbprobe_bulk.py swd-mem-raw-block --mode dedicated --clock-khz 10000 --mem-mode read --address 0x20000000 --words 998 --pattern-seed 0x12345678
read_us=6107 read_MBps=0.654
ack ok/wait/fault/error/protocol=1018/561/0/0/0
```

Repeated read sample:

```text
read_us=6070 read_MBps=0.658
ack ok/wait/fault/error/protocol=1018/575/0/0/0
read_us=6111 read_MBps=0.653
ack ok/wait/fault/error/protocol=1018/577/0/0/0
```

Final OpenOCD 128KB SRAM test:

```text
python skill\benchmark_l452_ram_openocd.py 10000 --length 0x20000 --work-dir skill\l452_hbprobe_fast_mem_20260617\raw4096_hotok_final_128k --timeout 120 --no-reset
openocd_returncode=0 actual_khz=10000 dpidr=0x2ba01477
write_s=0.190928 write_MBps=0.686
read_s=0.211872 read_MBps=0.619
verify_ok=True
```

Comparison against previous committed final:

| Path | Direct write | Direct read | OpenOCD 128KB write | OpenOCD 128KB read |
|---|---:|---:|---:|---:|
| Previous Vendor15 fast loop | 0.749 MB/s | 0.642 MB/s | 0.675 MB/s | 0.530 MB/s |
| Hot OK inline, marker off | 0.762 MB/s | 0.654-0.658 MB/s | 0.686 MB/s | 0.619 MB/s |

Conclusion:

- The `always_inline` hot OK path is a small but real improvement in the shipped no-marker path.
- Marker evidence says the next large gains will not come from USB packet size or small wrapper changes.
- The next high-value optimizations are:
  - specialize `SWD_TransferFastDelay()` for common MEM-AP read/write requests so request bits and parity are compile-time constants,
  - reduce per-transfer final restore / next-transfer setup when idle cycles are zero,
  - add finer marker pulses only in temporary debug builds to separate ACK decode, read/write data loop, parity, and output restore.

## Pause Note

As of 2026-06-17, SWD speed optimization is paused. The current state is committed with:

- OpenOCD hbprobe raw 4KB MEM-AP block path working.
- ProbeBridge firmware Vendor15 raw MEM-AP block path working.
- Dedicated-IO SWD 10MHz L452 SRAM benchmark verified through direct USB command and OpenOCD.
- Latest measured OpenOCD 128KB SRAM result: write `0.686 MB/s`, read `0.619 MB/s`, verify OK.

Next development should resume from the committed baseline instead of further tuning SWD bit timing immediately.
