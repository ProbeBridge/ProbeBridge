# ESP32-P4 dedicated IO IRAM vs SPM timing check - 2026-06-17

## Purpose

Before tuning SWD waveform delay counts, verify whether ESP32-P4 SPM/TCM text is faster than current IRAM for dedicated GPIO hot loops.

This matters because if SPM were faster, SWD timing should be tuned after moving the hot loop there. Otherwise delay calibration would need to be repeated.

## Firmware changes

- Enabled `HBPROBE_ENABLE_DEDICATED_IO_BENCHMARKS`.
- Added `HBPROBE_DEDIC_VERIFY_OPT_SPM` for the dedicated IO benchmark vendor request.
- Added static SPM variants of the existing dedicated GPIO verification loops.
- Updated `skill/dedicated_gpio_throughput_verify.py` with `--include-spm`.

Normal CMSIS-DAP SWD transfer behavior was not changed by this test. The new SPM path is benchmark-only.

## Build and placement

Build succeeded.

- `hbprobe.bin`: `0x959c0`
- app partition free: `0x6a640` bytes, 42%
- `.spm.text`: starts at `0x30100000`, size `0xeca`

Representative symbols:

```text
30100dc2 00000108 t hbprobe_dedic_verify_hot_spm
3010043c 00000112 t hbprobe_dedic_verify_loop_spm_csr_alt64_1
30100a96 0000011a t hbprobe_dedic_verify_loop_spm_csrw_alt64
4ff031d8 00000112 t hbprobe_dedic_verify_hot_iram
4ff02852 00000112 t hbprobe_dedic_verify_loop_csr_alt64_1
4ff02eac 0000011a t hbprobe_dedic_verify_loop_csrw_alt64
```

## Test command

```powershell
python skill\dedicated_gpio_throughput_verify.py --include-spm --repeats 3 --iterations 32768 --output-dir skill\captures\dedic_gpio_spm_compare_20260617
```

The command produced result files, but the wrapper hit the 180 s timeout after printing the result paths. The JSON/CSV/report files are present and usable.

## Key results

| Case | IRAM cycles/period median | SPM cycles/period median | IRAM est MHz | SPM est MHz |
|---|---:|---:|---:|---:|
| `csr-alt64-gpio7` | 12.094 | 18.188 | 29.767 | 19.794 |
| `csrw-alt64-gpio7` | 10.125 | 24.188 | 35.555 | 14.884 |
| `csr-alt-unroll128-gpio7` | 10.078 | 24.094 | 35.721 | 14.942 |

Baseline instruction throughput also got worse in SPM:

| Case | IRAM cycles/op median | SPM cycles/op median |
|---|---:|---:|
| `baseline-nop64-gpio7` | 1.031 | 1.547 |

## Conclusion

SPM/TCM is not faster for the current dedicated GPIO hot loops. It is consistently slower than IRAM in this benchmark.

Do not move SWD hot loops to SPM for the current ESP-IDF/ESP32-P4 configuration. Delay tuning and waveform duty work should use the IRAM path as the baseline.

## Next step

Tune dedicated-IO SWD waveform in IRAM:

- keep request / ACK / WDATA33 / RDATA33 in IRAM
- use symmetric SWCLK low/high primitives
- compensate read-side sample cost explicitly
- verify with 500 MHz LA capture and DSView decoder metadata

## Artifacts

- Raw JSON: `skill/captures/dedic_gpio_spm_compare_20260617/dedicated_gpio_results.json`
- CSV: `skill/captures/dedic_gpio_spm_compare_20260617/dedicated_gpio_results.csv`
- Auto report: `report/dedic_gpio_throughput_verification_20260617.md`
- Disassembly excerpts: `skill/captures/dedic_gpio_spm_compare_20260617/dedicated_gpio_disassembly_excerpts.md`
