# ESP32-P4 Dedicated GPIO 0x805 Throughput Verification

- Generated: 2026-06-15 13:27:26
- Firmware ELF: `G:\agent_test_project\daplinkv2_hw\code\hbprobe\build\hbprobe.elf`
- Iterations per run: `32768`; repeats: `7`
- USB VID/PID: `0d28:0205`
- Raw result directory: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350`

## Build And Clock Context

- Git HEAD: `04115e2945352af5f3c3e2bf2f42b04c552f45a4`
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
# CONFIG_SPIRAM_IGNORE_NOTFOUND is not set
# CONFIG_SPIRAM_USE_MEMMAP is not set
CONFIG_SPIRAM_USE_CAPS_ALLOC=y
# CONFIG_SPIRAM_USE_MALLOC is not set
CONFIG_SPIRAM_MEMTEST=y
# CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP is not set
# CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY is not set
# CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY is not set
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y
# CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_400 is not set
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=360
CONFIG_FREERTOS_HZ=1000
# CONFIG_COMPILER_OPTIMIZATION_LEVEL_DEBUG is not set
# CONFIG_COMPILER_OPTIMIZATION_DEFAULT is not set
CONFIG_COMPILER_OPTIMIZATION_LEVEL_RELEASE=y
CONFIG_ESP_SYSTEM_PMP_IDRAM_SPLIT=y
CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y
```

The firmware reports `cpu_hz` in every benchmark result. PM is disabled in sdkconfig, so the cycle counter is interpreted as CPU-clock cycles for these runs.

## Summary

| Group | Case | GPIO | Mask | Unroll | Status | cycles/op min/med/max | cycles/period min/med/max | est MHz min/med/max | Symbol | Section |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|
| A | `baseline-nop64-gpio7` | 7 | 0x1 | 64 | `[0]` | 1.031/1.031/1.031 | n/a | n/a | `hbprobe_dedic_verify_loop_nop64` | `.iram0.text` |
| B | `csr-set64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.073/6.073 | n/a | n/a | `hbprobe_dedic_verify_loop_csr_set64_1` | `.iram0.text` |
| B | `csr-clear64-gpio7` | 7 | 0x1 | 64 | `[0]` | 5.063/5.078/5.078 | n/a | n/a | `hbprobe_dedic_verify_loop_csr_clear64_1` | `.iram0.text` |
| B | `csr-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.073/6.073/6.073 | 12.146/12.146/12.146 | 29.640/29.640/29.640 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `.iram0.text` |
| C | `csr-alt64-mask1-gpio48` | 48 | 0x1 | 64 | `[0]` | 6.047/6.078/6.078 | 12.094/12.156/12.156 | 29.614/29.614/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `.iram0.text` |
| C | `csr-alt64-mask15-gpio48` | 48 | 0xf | 64 | `[0]` | 5.078/5.078/5.078 | 10.156/10.156/10.156 | 35.446/35.446/35.446 | `hbprobe_dedic_verify_loop_csr_alt64_15` | `.iram0.text` |
| C | `csrw-alt64-gpio48` | 48 | 0x1 | 64 | `[0]` | 5.063/5.063/5.078 | 10.125/10.125/10.156 | 35.446/35.555/35.555 | `hbprobe_dedic_verify_loop_csrw_alt64` | `.iram0.text` |
| D | `csr-alt64-mask1-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.073/6.073 | 12.094/12.146/12.146 | 29.640/29.640/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `.iram0.text` |
| D | `csr-alt64-mask3-gpio7` | 7 | 0x3 | 64 | `[0]` | 6.047/6.047/6.073 | 12.094/12.094/12.146 | 29.640/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_3` | `.iram0.text` |
| D | `csr-alt64-mask15-gpio7` | 7 | 0xf | 64 | `[0]` | 5.063/5.063/5.078 | 10.125/10.125/10.156 | 35.446/35.555/35.555 | `hbprobe_dedic_verify_loop_csr_alt64_15` | `.iram0.text` |
| E | `csr-imm-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.073/6.073 | 12.094/12.146/12.146 | 29.640/29.640/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `.iram0.text` |
| E | `csr-reg-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.073 | 12.094/12.094/12.146 | 29.640/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_reg_alt64` | `.iram0.text` |
| E | `csrw-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 5.063/5.063/5.063 | 10.125/10.125/10.125 | 35.555/35.555/35.555 | `hbprobe_dedic_verify_loop_csrw_alt64` | `.iram0.text` |
| E | `write-mask-alt64-gpio7` | 7 | 0x1 | 64 | `[0]` | 9.031/9.031/9.052 | 18.063/18.063/18.104 | 19.885/19.931/19.931 | `hbprobe_dedic_verify_loop_write_mask_alt64` | `.iram0.text` |
| F | `csr-alt-unroll1-gpio7` | 7 | 0x1 | 1 | `[0]` | 9.000/9.000/11.000 | n/a | n/a | `hbprobe_dedic_verify_loop_csr_alt1_1` | `.iram0.text` |
| F | `csr-alt-unroll2-gpio7` | 7 | 0x1 | 2 | `[0]` | 7.500/8.333/8.333 | 15.000/16.667/16.667 | 21.600/21.600/23.999 | `hbprobe_dedic_verify_loop_csr_alt2_1` | `.iram0.text` |
| F | `csr-alt-unroll4-gpio7` | 7 | 0x1 | 4 | `[0]` | 6.750/7.167/7.167 | 13.500/14.333/14.334 | 25.116/25.116/26.666 | `hbprobe_dedic_verify_loop_csr_alt4_1` | `.iram0.text` |
| F | `csr-alt-unroll8-gpio7` | 7 | 0x1 | 8 | `[0]` | 6.375/6.375/6.583 | 12.750/12.750/13.167 | 27.342/28.235/28.235 | `hbprobe_dedic_verify_loop_csr_alt8_1` | `.iram0.text` |
| F | `csr-alt-unroll16-gpio7` | 7 | 0x1 | 16 | `[0]` | 6.188/6.188/6.292 | 12.375/12.375/12.583 | 28.609/29.091/29.091 | `hbprobe_dedic_verify_loop_csr_alt16_1` | `.iram0.text` |
| F | `csr-alt-unroll32-gpio7` | 7 | 0x1 | 32 | `[0]` | 6.094/6.146/6.146 | 12.188/12.292/12.292 | 29.288/29.288/29.538 | `hbprobe_dedic_verify_loop_csr_alt32_1` | `.iram0.text` |
| F | `csr-alt-unroll64-gpio7` | 7 | 0x1 | 64 | `[0]` | 6.047/6.047/6.073 | 12.094/12.094/12.146 | 29.640/29.767/29.767 | `hbprobe_dedic_verify_loop_csr_alt64_1` | `.iram0.text` |
| F | `csr-alt-unroll128-gpio7` | 7 | 0x1 | 128 | `[0]` | 5.031/5.031/5.039 | 10.063/10.063/10.078 | 35.721/35.776/35.776 | `hbprobe_dedic_verify_loop_csr_alt128_1` | `.iram0.text` |

## Pad And Dedicated GPIO Mapping

- Default DAP/SWD dedicated bundle: channel 0 = GPIO7/SWCLK, channel 1 = GPIO8/SWDIO, channel 2 = GPIO6/nRESET.
- GPIO7 and GPIO8 are configured as input/output, no pull on SWCLK, pull-up on SWDIO, drive capability 3 in `hbprobe_dap_port_setup()`.
- GPIO48 audit path creates a temporary one-pin dedicated bundle, floating pull mode, drive capability 3, then restores the DAP/SWD bundle.
- Firmware-returned matrix/OE fields are in the raw JSON and CSV: `swclk_out_sel`, `swclk_output_enabled`, `swdio_out_sel`, `swdio_output_enabled`, `dedicated_out_mask`, `dedicated_in_mask`.

## Disassembly Evidence

- Full disassembly: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedicated_gpio_full_disassembly.txt`
- Symbol table: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedicated_gpio_symbols.txt`
- Excerpts: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedicated_gpio_disassembly_excerpts.md`

- `hbprobe_dedic_verify_hot_iram`: section `.iram0.text`, addr `4ff02e98`, size `00000110`
- `hbprobe_dedic_verify_loop_csr_alt128_1`: section `.iram0.text`, addr `4ff02624`, size `00000212`
- `hbprobe_dedic_verify_loop_csr_alt16_1`: section `.iram0.text`, addr `4ff02432`, size `00000050`
- `hbprobe_dedic_verify_loop_csr_alt1_1`: section `.iram0.text`, addr `4ff023b6`, size `00000014`
- `hbprobe_dedic_verify_loop_csr_alt2_1`: section `.iram0.text`, addr `4ff023ca`, size `00000018`
- `hbprobe_dedic_verify_loop_csr_alt32_1`: section `.iram0.text`, addr `4ff02482`, size `00000090`
- `hbprobe_dedic_verify_loop_csr_alt4_1`: section `.iram0.text`, addr `4ff023e2`, size `00000020`
- `hbprobe_dedic_verify_loop_csr_alt64_1`: section `.iram0.text`, addr `4ff02512`, size `00000112`
- `hbprobe_dedic_verify_loop_csr_alt64_15`: section `.iram0.text`, addr `4ff02948`, size `00000112`
- `hbprobe_dedic_verify_loop_csr_alt64_3`: section `.iram0.text`, addr `4ff02836`, size `00000112`
- `hbprobe_dedic_verify_loop_csr_alt8_1`: section `.iram0.text`, addr `4ff02402`, size `00000030`
- `hbprobe_dedic_verify_loop_csr_clear64_1`: section `.iram0.text`, addr `4ff022a4`, size `00000112`
- `hbprobe_dedic_verify_loop_csr_reg_alt64`: section `.iram0.text`, addr `4ff02a5a`, size `00000112`
- `hbprobe_dedic_verify_loop_csr_set64_1`: section `.iram0.text`, addr `4ff02192`, size `00000112`
- `hbprobe_dedic_verify_loop_csrw_alt64`: section `.iram0.text`, addr `4ff02b6c`, size `0000011a`
- `hbprobe_dedic_verify_loop_nop64`: section `.iram0.text`, addr `4ff02102`, size `00000090`
- `hbprobe_dedic_verify_loop_write_mask_alt64`: section `.iram0.text`, addr `4ff02c86`, size `00000212`

## External GPIO48 Capture

- Capture result: returncode `0`
- SR: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedic_gpio48_csr_alt64_20260615_132721.sr`
- DSView: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedic_gpio48_csr_alt64_20260615_132721.dsl`
- Waveform stats: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedic_gpio48_csr_alt64_20260615_132721.waveform_stats.txt`
- Stable-window waveform stats: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedic_gpio48_csr_alt64_20260615_132721.waveform_stats_stable.txt`
- CPU-frequency cross-check: `35.690856 MHz * 10.125 cycles/period = 361.371 MHz CPU-equivalent`

Full capture:

```text
========== Clock Continuity Report ==========
file: G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedic_gpio48_csr_alt64_20260615_132721.sr
signal: CH0
expected: 35.555477 MHz, period=28.125 ns
deviation threshold: +/-10.000%, gap threshold: 42.188 ns
edges processed: 639170
cycles measured: 319584

[frequency]
mean=35.690327 MHz, min=0.053402 MHz, max=38.461538 MHz, stdev=2.012624 MHz

[period]
mean=28.230 ns, min=26.000 ns, max=18726.000 ns, stdev=38.333 ns

[duty]
mean=52.834%, min=0.037%, max=99.979%

[bursts]
burst count: 8
burst 1: rises=1, periods=0, estimated_duration=0.028 us, start=0.000979718s, last_rise=0.000979718s
burst 2: rises=1, periods=0, estimated_duration=0.028 us, start=0.000998444s, last_rise=0.000998444s
burst 3: rises=1, periods=0, estimated_duration=0.028 us, start=0.001009194s, last_rise=0.001009194s
burst 4: rises=5, periods=4, estimated_duration=0.141 us, start=0.001011152s, last_rise=0.001011264s
burst 5: rises=8, periods=7, estimated_duration=0.225 us, start=0.001011320s, last_rise=0.001011514s
burst 6: rises=8, periods=7, estimated_duration=0.225 us, start=0.001011570s, last_rise=0.001011764s
burst 7: rises=8, periods=7, estimated_duration=0.225 us, start=0.001011820s, last_rise=0.001012014s
burst 8: rises=319553, periods=319552, estimated_duration=8987.448 us, start=0.001012070s, last_rise=0.010001550s

[inter-burst gaps]
gap 1->2: rise_to_rise=18726.000 ns, extra_gap=18697.875 ns
gap 2->3: rise_to_rise=10750.000 ns, extra_gap=10721.875 ns
gap 3->4: rise_to_rise=1958.000 ns, extra_gap=1929.875 ns
gap 4->5: rise_to_rise=56.000 ns, extra_gap=27.875 ns
gap 5->6: rise_to_rise=56.000 ns, extra_gap=27.875 ns
gap 6->7: rise_to_rise=56.000 ns, extra_gap=27.875 ns
gap 7->8: rise_to_rise=56.000 ns, extra_gap=27.875 ns

[continuity]
cycles outside deviation threshold: 9993
gap cycles: 7
estimated missing cycles: 1119
first deviation: cycle=1, t=0.000998444s, period=18726.000ns, freq=0.053402MHz
first gap: cycle=1, t=0.000998444s, period=18726.000ns, estimated_missing_cycles=665
RESULT: FAIL (gap detected)
```

Stable window:

```text
========== Clock Continuity Report ==========
file: G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedic_gpio48_csr_alt64_20260615_132721.sr
signal: CH0
window: skip_before_s=0.001012070, skip_after_s=None
expected: 35.555477 MHz, period=28.125 ns
deviation threshold: +/-10.000%, gap threshold: 42.188 ns
edges processed: 639105
cycles measured: 319551

[frequency]
mean=35.690856 MHz, min=23.809524 MHz, max=38.461538 MHz, stdev=2.008783 MHz

[period]
mean=28.132 ns, min=26.000 ns, max=42.000 ns, stdev=2.030 ns

[duty]
mean=52.834%, min=50.000%, max=71.429%

[bursts]
burst count: 1
burst 1: rises=319552, periods=319551, estimated_duration=8987.420 us, start=0.001012098s, last_rise=0.010001550s

[inter-burst gaps]
none

[continuity]
cycles outside deviation threshold: 9986
gap cycles: 0
estimated missing cycles: 0
first deviation: cycle=2, t=0.001012166s, period=42.000ns, freq=23.809524MHz
RESULT: PASS (continuous, no gap detected)
```

## Evidence-Graded Conclusion

The ordinary-instruction baseline, CSR-only set/clear loops, and alternating GPIO-output loops all run from IRAM in this build; the section column above is the audit point.
- Normal instruction baseline: `baseline-nop64-gpio7` measured 1.031/1.031/1.031 cycles/op, so the cycle-counting framework and IRAM fetch path are not the primary explanation for the 35 MHz class GPIO result.
- Immediate `csrsi/csrci 0x805` with a one-bit mask is slower: `csr-alt64-mask1-gpio48` measured 12.094/12.156/12.156 cycles/period, or 6.047/6.078/6.078 cycles/edge.
- The fastest audited dedicated GPIO side-effect paths are the four-bit immediate mask and `csrw`: `csr-alt64-mask15-gpio48` measured 10.156 cycles/period, and `csrw-alt64-gpio48` measured 10.125 cycles/period.
- GPIO7 and GPIO48 are in the same performance class when the same fast form is used: `csr-alt64-mask15-gpio7` measured 10.125 cycles/period and `csr-alt64-mask15-gpio48` measured 10.156 cycles/period.
- The unroll sweep shows loop/layout effects are not always negligible: unroll64 one-bit alternation measured 12.094 cycles/period, while unroll128 measured 10.063 cycles/period.
- The LL-style write-mask emulation is not the fast path in this build: `write-mask-alt64-gpio7` measured 18.063 cycles/period.

> Current configuration: the fastest audited dedicated GPIO `0x805` side-effect output forms have an externally observable throughput of about 5.06 to 5.08 CPU cycles per edge, or about 10.13 to 10.16 cycles per full square-wave period. This is the supported bottleneck statement for the tested GPIO7/GPIO48 paths.

This does not prove that all RISC-V CSR instructions intrinsically take five cycles. The one-bit immediate `csrsi/csrci` form, multi-bit mask form, `csrw` form, and write-mask emulation differ measurably, so the evidence points to the ESP32-P4 dedicated GPIO `0x805` side-effect/output update path plus instruction form/layout effects, not a generic CSR-instruction rule.

## Remaining Uncertainty

- The GPIO48 physical-frequency check depends on LA threshold, channel wiring, and sample-rate aliasing; the report keeps the raw `.sr` and DSView `.dsl` files for manual review.
- GPIO mask `0xf` toggles four dedicated bits, but the default DAP/SWD bundle maps only three pads in this firmware path; the fourth bit is not externally observed unless a four-pin bundle is added.
- TCM/zero-wait RAM is not separately configured by this ESP-IDF project; current audit verifies IRAM placement through the linker symbol table.

## Raw USB Log

Raw JSON: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_throughput_verify_20260615_132350\dedicated_gpio_results.json`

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
    "cycles": 2162710,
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
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312604904174805,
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
    "cycles": 2162696,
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
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312538146972656,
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
    "cycles": 2162702,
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
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312566757202148,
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
    "mode": 12308,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 2162696,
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
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312538146972656,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_nop64",
    "notes": "",
    "metric_from_firmware": 1.031,
    "run": 4
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12308,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 2162710,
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
    "target_gpio": 7,
    "total_ops": 2097152,
    "total_periods": 0,
    "cycles_per_op": 1.0312604904174805,
    "cycles_per_period": null,
    "estimated_mhz": null,
    "loop_symbol": "hbprobe_dedic_verify_loop_nop64",
    "notes": "",
    "metric_from_firmware": 1.031,
    "run": 5
  },
  {
    "magic": 1145194831,
    "version": 2,
    "mode": 12308,
    "status": 0,
    "iterations": 32768,
    "bits": 2097152,
    "cpu_hz": 360000000,
    "cycles": 2162714,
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
    "gpio48": 
```
