# 2026-06-17 L452 Vendor SWD Memory Benchmark

## Scope

This task added a minimal HBProbe vendor command for target SRAM write/read/verify benchmarking through SWD, using the existing DAPLink `SWD_Transfer()` path and the selected HBProbe SWD IO mode.

This is not yet an OpenOCD host-data memory download path. The firmware generates a deterministic pattern locally, writes it through AHB-AP DRW, reads it back, and returns timing/counter results over USB.

## Code Changes

- Added vendor command `ID_DAP_Vendor13` / `swd-mem-bench`.
- Added Python CLI:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py swd-mem-bench --mode dedicated --clock-khz <khz> --mem-mode rw --address 0x20000000 --words <words>
```

- Added DP/AP setup:
  - DPIDR read before ABORT/CTRL-STAT. Without this first read, the first ABORT/CTRL-STAT after SWJ switch returned protocol error on this setup.
  - DP ABORT clear `0x1f`.
  - CTRL/STAT power request `0x50000000`; poll `CDBGPWRUPACK`.
  - AP CSW `0x23000052`.
  - AP TAR/DRW posted read/write.
- Added WAIT retry in the vendor memory transfer helper.
- Added 1KB AHB-AP auto-increment boundary handling by resetting TAR every 256 words.

## Verification

Firmware build:

```powershell
idf.py -C code\hbprobe build
```

Result: passed.

Firmware flash:

```powershell
idf.py -C code\hbprobe -p COM23 flash
```

Result: passed.

SWD IDCODE smoke:

```powershell
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedicated --clock-khz 2000 --iterations 3 --swd-request 0x02 --timeout-ms 5000
```

Result: `last_data=0x2ba01477`, all 3 transfers OK.

## Benchmark Results

Target: STM32L452 SRAM at `0x20000000`.

Mode: HBProbe dedicated IO SWD.

| SWD clock request | Length | Result | Write | Read | ACK OK | WAIT | Notes |
|---:|---:|---|---:|---:|---:|---:|---|
| 2 MHz | 4 KB | pass | 0.290 MB/s | 0.267 MB/s | 2060 | 3 | First valid run after WAIT retry |
| 10 MHz | 4 KB | pass | 0.760 MB/s | 0.609 MB/s | 2060 | 963 | WAIT count rises sharply |
| 20 MHz | 4 KB | pass | 0.753 MB/s | 0.613 MB/s | 2060 | 959 | No material gain over 10 MHz |
| 10 MHz | 16 KB | pass | 0.733 MB/s | 0.605 MB/s | 8324 | 3775 | Pass after 1KB TAR chunking |
| 20 MHz | 16 KB | pass | 0.743 MB/s | 0.611 MB/s | 8324 | 3640 | Still flat vs 10 MHz |

A 16KB run before TAR chunking failed verification at index 0 after crossing the AP auto-increment boundary. Resetting TAR every 256 words fixed the issue.

## Findings

- The old OpenOCD RAM baseline was about `0.023 MB/s write` and `0.024 MB/s read`.
- This vendor-side generated-pattern path reaches about `0.73 MB/s write` and `0.61 MB/s read` at 10-20 MHz, so the previous baseline was dominated by OpenOCD/CMSIS-DAP packet scheduling rather than raw SWD bit toggling alone.
- Increasing requested SWD clock from 10 MHz to 20 MHz did not improve throughput. Current limiting factors are likely:
  - target/AP WAIT response rate,
  - per-word `SWD_Transfer()` software overhead,
  - AP posted access sequencing,
  - current dedicated IO SWD timing implementation.
- This command does not transfer payload data from host to target, so it cannot replace OpenOCD programming yet. It is a controlled lower-level benchmark for the next OpenOCD fast path.

## Next Step

Implement the OpenOCD hbprobe adapter vendor block memory path:

1. Add a host-data write command separate from generated-pattern benchmark.
2. Preserve 1KB TAR chunking and WAIT retry.
3. Map OpenOCD memory writes/reads to the vendor block command where address/size/alignment are suitable.
4. Re-run L452 SRAM benchmark and compare against this firmware-local benchmark.
5. After SRAM path is stable, reuse the same transport for RAM loader download and flash programming.
