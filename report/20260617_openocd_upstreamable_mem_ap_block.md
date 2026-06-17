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
