# ESP32-P4 Dedicated GPIO48 Runtime-Generated Loop Verification

- Generated: 2026-06-15 14:18:31
- Firmware ELF: `G:\agent_test_project\daplinkv2_hw\code\hbprobe\build\hbprobe.elf`
- Raw result directory: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738`
- Loop kind under test: `runtime-generated executable IRAM`, vendor request `0x19`.
- Alignment iterations per run: `32768`; repeats: `5`
- Git HEAD: `1c37f5954859e7eee913eb76842c96f74e058eda`
- IDF: `v6.0.1-2-g81c82aab`
- Config note: ESP system memprot/PMP IDRAM split is disabled for this benchmark so IDF permits the small `MALLOC_CAP_EXEC` generated-loop buffer.

## Cycle Summary

| Loop | Bundle | cycles/period min/med/max | cycles/op min/med/max | est MHz min/med/max | best pad | worst pad |
|---|---|---:|---:|---:|---:|---:|
| `csr-alt64-mask1` | `gpio7-default` | 10.125/10.125/10.141 | 5.063/5.063/5.070 | 35.500/35.555/35.555 | 1 | 30 |
| `csr-alt64-mask15` | `gpio7-default` | 10.125/10.125/10.156 | 5.063/5.063/5.078 | 35.446/35.555/35.555 | 1 | 31 |
| `csrw-alt64` | `gpio7-default` | 10.125/10.125/10.156 | 5.063/5.063/5.078 | 35.446/35.555/35.555 | 1 | 29 |
| `csr-alt64-mask1` | `gpio48-temp` | 10.125/10.125/10.141 | 5.063/5.063/5.070 | 35.500/35.555/35.555 | 1 | 31 |
| `csr-alt64-mask15` | `gpio48-temp` | 10.125/10.125/10.141 | 5.063/5.063/5.070 | 35.500/35.555/35.555 | 0 | 29 |
| `csrw-alt64` | `gpio48-temp` | 10.125/10.125/10.156 | 5.063/5.063/5.078 | 35.446/35.555/35.555 | 1 | 29 |

## Bundle And Loop Separation

- `runtime-generated loop`: the body is emitted into a 64-byte aligned executable internal-RAM buffer and selected by vendor request `0x19`; all new cycle data and all three new captures use this path.
- `GPIO7 default bundle`: existing DAP/SWD dedicated bundle, channel 0 mapped to GPIO7/SWCLK.
- `GPIO48 temporary bundle`: test-only one-pin dedicated bundle created on GPIO48, executed with the same generated loop, then deleted and the DAP/SWD bundle restored.
- `static loop`: previous `0x18` benchmark path with separately compiled IRAM functions. It is not used for the new GPIO48 captures in this report.

## GPIO48 Captures

| Loop | pad | bench cycles/period | bench MHz | stable result | SR | DSView |
|---|---:|---:|---:|---|---|---|
| `csr-alt64-mask1` | 0 | 10.125 | 35.555 | PASS (continuous, no gap detected) | `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csr_alt64_mask1_pad0_20260615_141812.sr` | `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csr_alt64_mask1_pad0_20260615_141812.dsl` |
| `csr-alt64-mask15` | 0 | 10.156 | 35.446 | PASS (continuous, no gap detected) | `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csr_alt64_mask15_pad0_20260615_141820.sr` | `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csr_alt64_mask15_pad0_20260615_141820.dsl` |
| `csrw-alt64` | 0 | 10.125 | 35.555 | PASS (continuous, no gap detected) | `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csrw_alt64_pad0_20260615_141827.sr` | `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csrw_alt64_pad0_20260615_141827.dsl` |

### csr-alt64-mask1 GPIO48 Stable Stats

```text
========== Clock Continuity Report ==========
file: G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csr_alt64_mask1_pad0_20260615_141812.sr
signal: CH0
window: skip_before_s=0.001011928, skip_after_s=None
expected: 35.555335 MHz, period=28.125 ns
deviation threshold: +/-10.000%, gap threshold: 42.188 ns
edges processed: 639103
cycles measured: 319550

[frequency]
mean=35.690158 MHz, min=25.000000 MHz, max=38.461538 MHz, stdev=2.003864 MHz

[period]
mean=28.131 ns, min=26.000 ns, max=40.000 ns, stdev=2.025 ns

[duty]
mean=52.834%, min=50.000%, max=68.421%

[bursts]
burst count: 1
burst 1: rises=319551, periods=319550, estimated_duration=8987.428 us, start=0.001011958s, last_rise=0.010001376s

[inter-burst gaps]
none

[continuity]
cycles outside deviation threshold: 9986
gap cycles: 0
estimated missing cycles: 0
first deviation: cycle=1, t=0.001011996s, period=38.000ns, freq=26.315789MHz
RESULT: PASS (continuous, no gap detected)
```

### csr-alt64-mask15 GPIO48 Stable Stats

```text
========== Clock Continuity Report ==========
file: G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csr_alt64_mask15_pad0_20260615_141820.sr
signal: CH0
window: skip_before_s=0.001010510, skip_after_s=None
expected: 35.445967 MHz, period=28.212 ns
deviation threshold: +/-10.000%, gap threshold: 42.318 ns
edges processed: 637246
cycles measured: 318621

[frequency]
mean=35.636645 MHz, min=23.809524 MHz, max=38.461538 MHz, stdev=2.277666 MHz

[period]
mean=28.218 ns, min=26.000 ns, max=42.000 ns, stdev=2.487 ns

[duty]
mean=52.895%, min=50.000%, max=71.429%

[bursts]
burst count: 1
burst 1: rises=318622, periods=318621, estimated_duration=8988.949 us, start=0.001010540s, last_rise=0.010001472s

[inter-burst gaps]
none

[continuity]
cycles outside deviation threshold: 9957
gap cycles: 0
estimated missing cycles: 0
first deviation: cycle=1, t=0.001010578s, period=38.000ns, freq=26.315789MHz
RESULT: PASS (continuous, no gap detected)
```

### csrw-alt64 GPIO48 Stable Stats

```text
========== Clock Continuity Report ==========
file: G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\gpio48_runtime_csrw_alt64_pad0_20260615_141827.sr
signal: CH0
window: skip_before_s=0.001012424, skip_after_s=None
expected: 35.555335 MHz, period=28.125 ns
deviation threshold: +/-10.000%, gap threshold: 42.188 ns
edges processed: 639149
cycles measured: 319573

[frequency]
mean=35.690662 MHz, min=25.000000 MHz, max=38.461538 MHz, stdev=2.007052 MHz

[period]
mean=28.132 ns, min=26.000 ns, max=40.000 ns, stdev=2.029 ns

[duty]
mean=52.825%, min=50.000%, max=68.421%

[bursts]
burst count: 1
burst 1: rises=319574, periods=319573, estimated_duration=8988.075 us, start=0.001012454s, last_rise=0.010002522s

[inter-burst gaps]
none

[continuity]
cycles outside deviation threshold: 9987
gap cycles: 0
estimated missing cycles: 0
first deviation: cycle=1, t=0.001012492s, period=38.000ns, freq=26.315789MHz
RESULT: PASS (continuous, no gap detected)
```

## Evidence-Graded Conclusion

- This report uses the same runtime-generated loop for GPIO7/default-bundle cycle reference and GPIO48/temp-bundle cycle/capture tests.
- GPIO48/temp-bundle runtime-generated `csr-alt64-mask1` measured 10.125/10.125/10.141 cycles/period; this reaches the 10.125 cycles/period class.
- GPIO48/temp-bundle runtime-generated `csr-alt64-mask15` measured 10.125/10.125/10.141 cycles/period, and `csrw-alt64` measured 10.125/10.125/10.156 cycles/period.
- GPIO7/default-bundle runtime-generated references are 10.125/10.125/10.141 for mask1, 10.125/10.125/10.156 for mask15, and 10.125/10.125/10.156 for csrw.
- Therefore the GPIO48 temporary dedicated bundle is not intrinsically limited to the previous ~12.078 cycles/period result when driven by the runtime-generated 64-op loop.
- The previous ~12.078 GPIO48 result is best treated as specific to the old static unroll128 path or its surrounding compiled layout, not as a GPIO48 one-bit bundle limit.
- All three GPIO48 external captures passed stable-window continuity with no detected gap.

## Raw Artifacts

- JSON: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\dedicated_gpio_gpio48_runtime_verify.json`
- CSV: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\dedicated_gpio_gpio48_runtime_verify.csv`
- Log: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\dedicated_gpio_gpio48_runtime_verify.log`
- Generated loop listing: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\generated_gpio48_runtime_loop_listing.txt`
- Full firmware disassembly: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\dedicated_gpio_full_disassembly.txt`
- Disassembly excerpts: `G:\agent_test_project\daplinkv2_hw\skill\captures\dedic_gpio_gpio48_runtime_20260615_141738\dedicated_gpio_disassembly_excerpts.md`
