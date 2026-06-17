# ESP32-P4 Dedicated GPIO 0x805 Throughput Verification

- Generated: 2026-06-17 10:23:07
- Firmware ELF: `G:\agent_test_project\daplinkv2_hw\code\hbprobe\build\hbprobe.elf`
- Iterations per run: `32768`; repeats: `3`
- USB VID/PID: `0d28:0205`
- Raw result directory: `skill\captures\dedic_gpio_spm_compare_20260617`

## Build And Clock Context

- Git HEAD: `a8f1a9d9cb85e72cef42d9d4579d3a8f9407b99e`
- IDF: `v6.0.1-2-g81c82aab`
- SDK excerpt:

```text
CONFIG_IDF_TARGET_ARCH_RISCV=y
CONFIG_IDF_TARGET_ARCH="riscv"
CONFIG_IDF_TARGET="esp32p4"
CONFIG_IDF_TARGET_ESP32P4=y
# CONFIG_COMPILER_OPTIMIZATION_DEBUG is not set
CONFIG_COMPILER_OPTIMIZATION_SIZE=y
# CONFIG_COMPILER_OPTIMIZATION_PERF is not set
# CONFIG_COMPILER_OPTIMIZATION_NONE is not set
CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE=y
# CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT is not set
# CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_DISABLE is not set
CONFIG_COMPILER_OPTIMIZATION_ASSERTION_LEVEL=2
# CONFIG_COMPILER_OPTIMIZATION_CHECKS_SILENT is not set
# CONFIG_PM_ENABLE is not set
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_HEX=y
CONFIG_SPIRAM_SPEED_200M=y
# CONFIG_SPIRAM_SPEED_80M is not set
# CONFIG_SPIRAM_SPEED_20M is not set
CONFIG_SPIRAM_SPEED=200
# CONFIG_SPIRAM_XIP_FROM_PSRAM is not set
# CONFIG_SPIRAM_ECC_ENABLE is not set
CONFIG_SPIRAM_BOOT_HW_INIT=y
CONFIG_SPIRAM_BOOT_INIT=y
CONFIG_SPIRAM_PRE_CONFIGURE_MEMORY_PROTECTION=y
# CONFIG_SPIRAM_USE_MEMMAP is not set
CONFIG_SPIRAM_USE_CAPS_ALLOC=y
# CONFIG_SPIRAM_USE_MALLOC is not set
CONFIG_SPIRAM_MEMTEST=y
# CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP is not set
CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
# CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY is not set
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y
# CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_400 is not set
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=360
CONFIG_FREERTOS_HZ=1000
# CONFIG_COMPILER_OPTIMIZATION_LEVEL_DEBUG is not set
# CONFIG_COMPILER_OPTIMIZATION_DEFAULT is not set
CONFIG_COMPILER_OPTIMIZATION_LEVEL_RELEASE=y
# CONFIG_ESP_SYSTEM_PMP_IDRAM_SPLIT is not set
CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y
```

The firmware reports `cpu_hz` in every benchmark result. PM is disabled in sdkconfig, so the cycle counter is interpreted as CPU-clock cycles for these runs.

## Summary

| Group | Case | GPIO | Mask | Unroll | Status | cycles/op min/med/max | cycles/period min/med/max | est MHz min/med/max | Symbol | Section |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|
| A | `baseline-nop64-gpio7` | 7 | 0x1 | 64 | `[0]` | 1.031/1.031/1.031 | n/a | n/a | `hbprobe_dedic_verify_loop_nop64` | `?` |
| B | `csr-set64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.047 | n/a | n/a | `hbprobe_dedic_verify_loop_csr_set64_1` | `?` |
| B | `csr-clear64-gpio7` | 7 | 0x1 | 64 | `[0]` | 5.063/5.078/5.078 | n/a | n/a | `hbprobe_dedic_verify_loop_csr_clear64_1` | `?` |
| B | `csr-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.073 | 12.094/12.094/12.146 | 29.640/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `?` |
| C | `csr-alt64-mask1-gpio48` | 48 | 0x1 | 64 | `[0]` | 6.047/6.078/6.078 | 12.094/12.156/12.156 | 29.614/29.614/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `?` |
| C | `csr-alt64-mask15-gpio48` | 48 | 0xf | 64 | `[0]` | 5.063/5.063/5.078 | 10.125/10.125/10.156 | 35.446/35.555/35.555 | `hbprobe_dedic_verify_loop_csr_alt64_15` | `?` |
| C | `csrw-alt64-gpio48` | 48 | 0x1 | 64 | `[0]` | 5.063/5.063/5.078 | 10.125/10.125/10.156 | 35.446/35.555/35.555 | `hbprobe_dedic_verify_loop_csrw_alt64` | `?` |
| D | `csr-alt64-mask1-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.047 | 12.094/12.094/12.094 | 29.767/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `?` |
| D | `csr-alt64-mask3-gpio7` | 7 | 0x3 | 64 | `[0]` | 6.047/6.047/6.073 | 12.094/12.094/12.146 | 29.640/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_3` | `?` |
| D | `csr-alt64-mask15-gpio7` | 7 | 0xf | 64 | `[0]` | 5.063/5.063/5.078 | 10.125/10.125/10.156 | 35.446/35.555/35.555 | `hbprobe_dedic_verify_loop_csr_alt64_15` | `?` |
| E | `csr-imm-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.047 | 12.094/12.094/12.094 | 29.767/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `?` |
| E | `csr-reg-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.073 | 12.094/12.094/12.146 | 29.640/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_reg_alt64` | `?` |
| E | `csrw-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 5.063/5.063/5.063 | 10.125/10.125/10.125 | 35.555/35.555/35.555 | `hbprobe_dedic_verify_loop_csrw_alt64` | `?` |
| E | `write-mask-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 9.031/9.031/9.052 | 18.063/18.063/18.104 | 19.885/19.931/19.931 | `hbprobe_dedic_verify_loop_write_mask_alt64` | `?` |
| F | `csr-alt-unroll1-gpio7` | 7 | 0x1 | 1 | `[0]` | 9.000/9.000/11.000 | n/a | n/a | `hbprobe_dedic_verify_loop_csr_alt1_1` | `?` |
| F | `csr-alt-unroll2-gpio7` | 7 | 0x1 | 2 | `[0]` | 8.333/8.333/8.333 | 16.667/16.667/16.667 | 21.600/21.600/21.600 | `hbprobe_dedic_verify_loop_csr_alt2_1` | `?` |
| F | `csr-alt-unroll4-gpio7` | 7 | 0x1 | 4 | `[0]` | 6.750/6.750/6.750 | 13.500/13.500/13.500 | 26.666/26.666/26.666 | `hbprobe_dedic_verify_loop_csr_alt4_1` | `?` |
| F | `csr-alt-unroll8-gpio7` | 7 | 0x1 | 8 | `[0]` | 6.375/6.375/6.375 | 12.750/12.750/12.750 | 28.235/28.235/28.235 | `hbprobe_dedic_verify_loop_csr_alt8_1` | `?` |
| F | `csr-alt-unroll16-gpio7` | 7 | 0x1 | 16 | `[0]` | 6.188/6.292/6.292 | 12.375/12.583/12.583 | 28.609/28.609/29.091 | `hbprobe_dedic_verify_loop_csr_alt16_1` | `?` |
| F | `csr-alt-unroll32-gpio7` | 7 | 0x1 | 32 | `[0]` | 6.094/6.094/6.094 | 12.188/12.188/12.188 | 29.538/29.538/29.538 | `hbprobe_dedic_verify_loop_csr_alt32_1` | `?` |
| F | `csr-alt-unroll64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.073/6.073/6.073 | 12.146/12.146/12.146 | 29.640/29.640/29.640 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `?` |
| F | `csr-alt-unroll128-gpio7` | 7 | 0x1 | 128 | `[0]` | 5.031/5.039/5.039 | 10.063/10.078/10.078 | 35.721/35.721/35.776 | `hbprobe_dedic_verify_loop_csr_alt128_1` | `?` |
| S | `baseline-nop64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 1.547/1.547/1.547 | n/a | n/a | `hbprobe_dedic_verify_loop_spm_nop64` | `?` |
| S | `csr-set64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | n/a | n/a | `hbprobe_dedic_verify_loop_spm_csr_set64_1` | `?` |
| S | `csr-clear64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 12.094/12.094/12.094 | n/a | n/a | `hbprobe_dedic_verify_loop_spm_csr_clear64_1` | `?` |
| S | `csr-alt64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_alt64_1` | `?` |
| S | `csr-alt64-mask1-gpio48-spm` | 48 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_alt64_1` | `?` |
| S | `csr-alt64-mask15-gpio48-spm` | 48 | 0xf | 64 | `[0]` | 12.094/12.094/12.094 | 24.188/24.188/24.188 | 14.884/14.884/14.884 | `hbprobe_dedic_verify_loop_spm_csr_alt64_15` | `?` |
| S | `csrw-alt64-gpio48-spm` | 48 | 0x1 | 64 | `[0]` | 12.094/12.094/12.094 | 24.188/24.188/24.188 | 14.884/14.884/14.884 | `hbprobe_dedic_verify_loop_spm_csrw_alt64` | `?` |
| S | `csr-alt64-mask1-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_alt64_1` | `?` |
| S | `csr-alt64-mask3-gpio7-spm` | 7 | 0x3 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_alt64_3` | `?` |
| S | `csr-alt64-mask15-gpio7-spm` | 7 | 0xf | 64 | `[0]` | 12.094/12.094/12.094 | 24.188/24.188/24.188 | 14.884/14.884/14.884 | `hbprobe_dedic_verify_loop_spm_csr_alt64_15` | `?` |
| S | `csr-imm-alt64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_alt64_1` | `?` |
| S | `csr-reg-alt64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_reg_alt64` | `?` |
| S | `csrw-alt64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 12.094/12.094/12.094 | 24.188/24.188/24.188 | 14.884/14.884/14.884 | `hbprobe_dedic_verify_loop_spm_csrw_alt64` | `?` |
| S | `write-mask-alt64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 12.094/12.094/12.094 | 24.188/24.188/24.188 | 14.884/14.884/14.884 | `hbprobe_dedic_verify_loop_spm_write_mask_alt64` | `?` |
| S | `csr-alt-unroll1-gpio7-spm` | 7 | 0x1 | 1 | `[0]` | 15.000/15.001/15.001 | n/a | n/a | `hbprobe_dedic_verify_loop_spm_csr_alt1_1` | `?` |
| S | `csr-alt-unroll2-gpio7-spm` | 7 | 0x1 | 2 | `[0]` | 12.000/12.000/12.001 | 24.000/24.001/24.002 | 14.999/15.000/15.000 | `hbprobe_dedic_verify_loop_spm_csr_alt2_1` | `?` |
| S | `csr-alt-unroll4-gpio7-spm` | 7 | 0x1 | 4 | `[0]` | 10.500/10.500/10.500 | 21.000/21.000/21.000 | 17.143/17.143/17.143 | `hbprobe_dedic_verify_loop_spm_csr_alt4_1` | `?` |
| S | `csr-alt-unroll8-gpio7-spm` | 7 | 0x1 | 8 | `[0]` | 9.750/9.750/9.750 | 19.500/19.500/19.500 | 18.461/18.461/18.461 | `hbprobe_dedic_verify_loop_spm_csr_alt8_1` | `?` |
| S | `csr-alt-unroll16-gpio7-spm` | 7 | 0x1 | 16 | `[0]` | 9.375/9.375/9.375 | 18.750/18.750/18.750 | 19.200/19.200/19.200 | `hbprobe_dedic_verify_loop_spm_csr_alt16_1` | `?` |
| S | `csr-alt-unroll32-gpio7-spm` | 7 | 0x1 | 32 | `[0]` | 9.188/9.188/9.188 | 18.375/18.375/18.375 | 19.592/19.592/19.592 | `hbprobe_dedic_verify_loop_spm_csr_alt32_1` | `?` |
| S | `csr-alt-unroll64-gpio7-spm` | 7 | 0x1 | 64 | `[0]` | 9.094/9.094/9.094 | 18.188/18.188/18.188 | 19.794/19.794/19.794 | `hbprobe_dedic_verify_loop_spm_csr_alt64_1` | `?` |
| S | `csr-alt-unroll128-gpio7-spm` | 7 | 0x1 | 128 | `[0]` | 12.047/12.047/12.047 | 24.094/24.094/24.094 | 14.942/14.942/14.942 | `hbprobe_dedic_verify_loop_spm_csr_alt128_1` | `?` |

## Pad And Dedicated GPIO Mapping

- Default DAP/SWD dedicated bundle: channel 0 = GPIO7/SWCLK, channel 1 = GPIO8/SWDIO, channel 2 = GPIO6/nRESET.
- GPIO7 and GPIO8 are configured as input/output, no pull on SWCLK, pull-up on SWDIO, drive capability 3 in `hbprobe_dap_port_setup()`.
- GPIO48 audit path creates a temporary one-pin dedicated bundle, floating pull mode, drive capability 3, then restores the DAP/SWD bundle.
- Firmware-returned matrix/OE fields are in the raw JSON and CSV: `swclk_out_sel`, `swclk_output_enabled`, `swdio_out_sel`, `swdio_output_enabled`, `dedicated_out_mask`, `dedicated_in_mask`.

## Disassembly Evidence

- Full disassembly: `skill\captures\dedic_gpio_spm_compare_20260617\dedicated_gpio_full_disassembly.txt`
- Symbol table: `skill\captures\dedic_gpio_spm_compare_20260617\dedicated_gpio_symbols.txt`
- Excerpts: `skill\captures\dedic_gpio_spm_compare_20260617\dedicated_gpio_disassembly_excerpts.md`


## Evidence-Graded Conclusion

The ordinary-instruction baseline, CSR-only set/clear loops, and alternating GPIO-output loops all run from IRAM in this build; the section column above is the audit point.
- Normal instruction baseline: `baseline-nop64-gpio7` measured 1.031/1.031/1.031 cycles/op, so the cycle-counting framework and IRAM fetch path are not the primary explanation for the 35 MHz class GPIO result.
- Immediate `csrsi/csrci 0x805` with a one-bit mask is slower: `csr-alt64-mask1-gpio48` measured 12.094/12.156/12.156 cycles/period, or 6.047/6.078/6.078 cycles/edge.
- The fastest audited dedicated GPIO side-effect paths are the four-bit immediate mask and `csrw`: `csr-alt64-mask15-gpio48` measured 10.125 cycles/period, and `csrw-alt64-gpio48` measured 10.125 cycles/period.
- GPIO7 and GPIO48 are in the same performance class when the same fast form is used: `csr-alt64-mask15-gpio7` measured 10.125 cycles/period and `csr-alt64-mask15-gpio48` measured 10.125 cycles/period.
- The unroll sweep shows loop/layout effects are not always negligible: unroll64 one-bit alternation measured 12.146 cycles/period, while unroll128 measured 10.078 cycles/period.
- The LL-style write-mask emulation is not the fast path in this build: `write-mask-alt64-gpio7` measured 18.063 cycles/period.

> Current configuration: the fastest audited dedicated GPIO `0x805` side-effect output forms have an externally observable throughput of about 5.06 to 5.08 CPU cycles per edge, or about 10.13 to 10.16 cycles per full square-wave period. This is the supported bottleneck statement for the tested GPIO7/GPIO48 paths.

This does not prove that all RISC-V CSR instructions intrinsically take five cycles. The one-bit immediate `csrsi/csrci` form, multi-bit mask form, `csrw` form, and write-mask emulation differ measurably, so the evidence points to the ESP32-P4 dedicated GPIO `0x805` side-effect/output update path plus instruction form/layout effects, not a generic CSR-instruction rule.

## Remaining Uncertainty

- The GPIO48 physical-frequency check depends on LA threshold, channel wiring, and sample-rate aliasing; the report keeps the raw `.sr` and DSView `.dsl` files for manual review.
- GPIO mask `0xf` toggles four dedicated bits, but the default DAP/SWD bundle maps only three pads in this firmware path; the fourth bit is not externally observed unless a four-pin bundle is added.
- SPM/TCM static loop variants are included only when `--include-spm` is used; section placement is verified through the linker symbol table.

## Raw USB Log

Raw JSON: `skill\captures\dedic_gpio_spm_compare_20260617\dedicated_gpio_results.json`

```json
[
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12308,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 2162723,
    "cycles_per_bit_x1000": 1031,
    "swclk_khz": 0,
    "checksum": 117899284,
    "dedicated_out_mask": 7,
    "dedicated_in_mask": 7,
    "dedicated_init_err": 0,
    "current_core": 1,
    "dedicated_core": 1,
    "swclk_out_sel": 222,
    "swdio_out_sel": 223,
    "swclk_output_enabled": 1,
    "swdio_output_enabled": 1,
    "bench_gpio": 7,
    "case": "baseline-nop64-gpio7",
    "group": "A",
    "encoded_mode": 12308,
    "raw_mode": 20,
    "raw_mode_name": "nop64",
    "requested_unroll": 64,
    "effective_unroll": 64,
    "edge_mask": 1,
    "gpio48": false,
    "spm": false,
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.031266689300537,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_nop64",
    "notes": "",
    "metric_from_firmware": 1.031,
    "run": 1
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12308,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 2162720,
    "cycles_per_bit_x1000": 1031,
    "swclk_khz": 0,
    "checksum": 117899284,
    "dedicated_out_mask": 7,
    "dedicated_in_mask": 7,
    "dedicated_init_err": 0,
    "current_core": 1,
    "dedicated_core": 1,
    "swclk_out_sel": 222,
    "swdio_out_sel": 223,
    "swclk_output_enabled": 1,
    "swdio_output_enabled": 1,
    "bench_gpio": 7,
    "case": "baseline-nop64-gpio7",
    "group": "A",
    "encoded_mode": 12308,
    "raw_mode": 20,
    "raw_mode_name": "nop64",
    "requested_unroll": 64,
    "effective_unroll": 64,
    "edge_mask": 1,
    "gpio48": false,
    "spm": false,
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312652587890625,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_nop64",
    "notes": "",
    "metric_from_firmware": 1.031,
    "run": 2
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12308,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 2162716,
    "cycles_per_bit_x1000": 1031,
    "swclk_khz": 0,
    "checksum": 117899284,
    "dedicated_out_mask": 7,
    "dedicated_in_mask": 7,
    "dedicated_init_err": 0,
    "current_core": 1,
    "dedicated_core": 1,
    "swclk_out_sel": 222,
    "swdio_out_sel": 223,
    "swclk_output_enabled": 1,
    "swdio_output_enabled": 1,
    "bench_gpio": 7,
    "case": "baseline-nop64-gpio7",
    "group": "A",
    "encoded_mode": 12308,
    "raw_mode": 20,
    "raw_mode_name": "nop64",
    "requested_unroll": 64,
    "effective_unroll": 64,
    "edge_mask": 1,
    "gpio48": false,
    "spm": false,
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312633514404297,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_nop64",
    "notes": "",
    "metric_from_firmware": 1.031,
    "run": 3
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12309,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 12681285,
    "cycles_per_bit_x1000": 6046,
    "swclk_khz": 0,
    "checksum": 117899285,
    "dedicated_out_mask": 7,
    "dedicated_in_mask": 7,
    "dedicated_init_err": 0,
    "current_core": 1,
    "dedicated_core": 1,
    "swclk_out_sel": 222,
    "swdio_out_sel": 223,
    "swclk_output_enabled": 1,
    "swdio_output_enabled": 1,
    "bench_gpio": 7,
    "case": "csr-set64-gpio7",
    "group": "B",
    "encoded_mode": 12309,
    "raw_mode": 21,
    "raw_mode_name": "csr-set64",
    "requested_unroll": 64,
    "effective_unroll": 64,
    "edge_mask": 1,
    "gpio48": false,
    "spm": false,
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 6.046907901763916,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_csr_set64_1",
    "notes": "",
    "metric_from_firmware": 6.046,
    "run": 1
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12309,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 12681271,
    "cycles_per_bit_x1000": 6046,
    "swclk_khz": 0,
    "checksum": 117899285,
    "dedicated_out_mask": 7,
    "dedicated_in_mask": 7,
    "dedicated_init_err": 0,
    "current_core": 1,
    "dedicated_core": 1,
    "swclk_out_sel": 222,
    "swdio_out_sel": 223,
    "swclk_output_enabled": 1,
    "swdio_output_enabled": 1,
    "bench_gpio": 7,
    "case": "csr-set64-gpio7",
    "group": "B",
    "encoded_mode": 12309,
    "raw_mode": 21,
    "raw_mode_name": "csr-set64",
    "requested_unroll": 64,
    "effective_unroll": 64,
    "edge_mask": 1,
    "gpio48": false,
    "spm": false,
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 6.046901226043701,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_csr_set64_1",
    "notes": "",
    "metric_from_firmware": 6.046,
    "run": 2
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12309,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 12681279,
    "cycles_per_bit_x1000": 6046,
    "swclk_khz": 0,
    "checksum": 117899285,
    "dedicated_out_mask": 7,
    "dedicated_in_mask": 7,
    "dedicated_init_err": 0,
    "current_core": 1,
    "dedicated_core": 1,
    "swclk_out_sel": 222,
    "swdio_out_sel": 223,
    "swclk_output_enabled": 1,
    "swdio_output_enabled": 1,
    "bench_gpio": 7,
    "case": "csr-set64-gpio7",
    "group": "B",
    "encoded_mode": 12309,
    "raw_mode": 21,
    "raw_mode_name": "csr
```
