# 2026-06-17 L452 OpenOCD HBProbe Fast Memory Path

## Scope

Implemented and verified a first OpenOCD memory fast path for HBProbe SWD.

This is a host-data path, unlike the previous firmware-local generated-pattern benchmark. OpenOCD `load_image` now passes real host buffer data through a HBProbe vendor command, and `dump_image` reads target SRAM back through the same path.

## Firmware Changes

- Added vendor command `ID_DAP_Vendor14` / `0x8e` for SWD memory block write/read.
- Packet limit: `96` 32-bit words per vendor command, so command and response stay under the 512-byte CMSIS-DAP bulk packet size.
- Reused the existing SWD transfer helper, WAIT retry, DP power-up, AP CSW/TAR/DRW access.
- Fixed MEM-AP auto-increment boundary handling:
  - Initial implementation only limited chunks to 256 words.
  - Correct rule must also account for current address alignment:
    `boundary_words = 256 - (((address / 4) + offset) & 255)`.
  - Without this, a 96-word host block starting at byte offset 768 crossed a 1KB TAR boundary and corrupted multi-block transfers.

## OpenOCD Changes

External repo: `G:\daplink_hs\openocd-hb`.

- Added optional `swd_driver.mem_block()` hook.
- `arm_adi_v5.c` uses the hook only for conservative cases:
  - SWD adapter provides the hook.
  - MEM-AP AP0.
  - ADIv5, not ADIv6.
  - 32-bit access.
  - aligned address.
  - incrementing address.
- HBProbe adapter implements the hook by chunking OpenOCD memory transfers into 96-word vendor commands.
- Other adapters keep `mem_block = NULL` and continue using the original ADIv5 path.

Existing external `configure.ac` modification was not touched or committed.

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

OpenOCD build:

```bash
cd /g/daplink_hs/openocd-hb
env PATH=/mingw64/bin:/usr/bin:/bin make -j4
```

Result: passed.

Firmware-local generated-pattern 16KB benchmark:

```powershell
python -B code\hbprobe\tools\hbprobe_bulk.py swd-mem-bench --mode dedicated --clock-khz 10000 --mem-mode rw --address 0x20000000 --words 4096 --timeout-ms 10000
```

Result: pass, write `0.736 MB/s`, read `0.614 MB/s`.

Python host-payload multi-block 8KB direct vendor test:

Result: SHA256 match.

OpenOCD 8KB SRAM load/dump at `0x20001000`:

- Write: `521.308 KiB/s`
- Read: `448.707 KiB/s`
- SHA256: match

OpenOCD 32KB SRAM load/dump at `0x20001000`:

- Write: `490.098 KiB/s`
- Read: `433.892 KiB/s`
- SHA256: match

Logs and artifacts:

- `skill/l452_hbprobe_fast_mem_20260617/openocd_fast_mem_wait8k_fixed.log`
- `skill/l452_hbprobe_fast_mem_20260617/openocd_fast_mem_32k_fixed.log`
- `skill/l452_hbprobe_fast_mem_20260617/ram_pattern_32k.bin`
- `skill/l452_hbprobe_fast_mem_20260617/ram_readback_32k_fixed.bin`

## Current Performance

Compared with the earlier generic OpenOCD/CMSIS-DAP path around `0.023 MB/s`, the new OpenOCD fast path reaches roughly:

- Write: `0.48 MB/s`
- Read: `0.42 MB/s`

This is about a 18-21x improvement for SRAM load/dump, but still below the firmware-local generated-pattern benchmark because real host payload is still limited to one 512-byte CMSIS-DAP packet per 96 words.

## Next Step

Increase packet efficiency:

1. Add a larger HB bridge bulk command or multi-packet streaming command for memory blocks.
2. Avoid per-96-word DP power-up and setup overhead where the OpenOCD session already guarantees link state.
3. Keep 1KB TAR boundary splitting inside firmware.
4. Re-test SRAM at 10/20MHz and then use this transport to download a RAM flash loader.
