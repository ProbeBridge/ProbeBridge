# H750 SRAM OpenOCD Benchmark Script Report - 2026-06-12

## Added Script

Path:

- `skill/benchmark_h750_ram_openocd.py`

Basic usage:

```bash
python skill/benchmark_h750_ram_openocd.py 10000
```

The positional argument is SWD frequency in kHz. The example above runs OpenOCD with `adapter speed 10000`.

Default assumptions:

- RAM loader address: `0x20000000`
- Test address: `0x24000000`
- Test length: `0x80000` bytes
- OpenOCD interface: `interface/daplink-bulk.cfg`
- OpenOCD target: `target/stm32h7x.cfg`

This matches the requirement: when the RAM loader uses `0x20000000`, the benchmark writes and reads `0x24000000` with length `0x80000`.

Useful overrides:

```bash
python skill/benchmark_h750_ram_openocd.py 20000 --address 0x24000000 --length 0x80000
python skill/benchmark_h750_ram_openocd.py 10000 --openocd G:\daplink_hs\openocd-hb\install\bin\openocd.exe
python skill/benchmark_h750_ram_openocd.py 10000 --no-reset
```

## What It Does

1. Generates a deterministic binary pattern.
2. Calls OpenOCD with the requested SWD speed.
3. Halts the STM32H750 target.
4. Writes the pattern to SRAM using `load_image`.
5. Reads the same SRAM range using `dump_image`.
6. Compares the readback against the pattern locally.
7. Writes a JSON result and OpenOCD log under `skill/h750_ram_rw_<freq>k_<timestamp>/`.

Return codes:

- `0`: OpenOCD succeeded and readback matched.
- `2`: OpenOCD succeeded but readback mismatch.
- Other nonzero: OpenOCD or script failure.

## Verification Run

Command:

```bash
python skill/benchmark_h750_ram_openocd.py 10000
```

Result:

- Address: `0x24000000`
- Length: `0x80000` / `524288` bytes
- OpenOCD actual clock: `10000 kHz`
- DPIDR: `0x6ba02477`
- Write time: `7.119340 s`
- Write speed: `0.074 MB/s`
- Read time: `8.770093 s`
- Read speed: `0.060 MB/s`
- Verify: pass

Output directory:

- `skill/h750_ram_rw_10000k_20260612_143207/`

The low MB/s result is a baseline for OpenOCD `load_image`/`dump_image` through the current CMSIS-DAP path. The script is now available for frequency sweeps and later RAM-loader/multi-queue comparisons.

