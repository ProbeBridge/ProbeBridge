# LA Protocol Batch Task4 Status - 2026-06-17

Base commit: `a478440 tools: fail counter validation on sequence errors`

## Scope

Task4 is the protocol batch test expansion/status task. This commit does not change firmware, LA streaming, PRLE encoder, USB path, BitScrambler, or host frame format.

Changed file:

- `skill/la_protocol_batch_test.py`

The only code change is that the `counter` case now calls `skill/la_counter_gap_analyze.py --fail-on-errors`, so a counter sequence/channel error returns a failing exit code instead of being silently accepted.

## Runnable Batch Result

Command:

```bash
python3 skill/la_protocol_batch_test.py \
  --output-dir capture/la_protocol_batch_20260617_task4_runnable \
  --protocol spi --protocol uart --protocol pwm \
  --dsview \
  --target-bytes 262144 \
  --psram-buffer-bytes 1048576 \
  --stream-drain-seconds 0.3 \
  --timeout-ms 10000 \
  --stream-timeout-ms 100 \
  --sample-rate-hz 40000000
```

Result manifest:

- `capture/la_protocol_batch_20260617_task4_runnable/manifest.json`

Generated artifacts:

- SPI: `spi.sr`, `spi.dsl`, `spi.prle.bin`, `spi.sigrok.txt`
- UART: `uart.sr`, `uart.dsl`, `uart.prle.bin`, `uart.sigrok.txt`
- PWM: `pwm.sr`, `pwm.dsl`, `pwm.prle.bin`

## Result Table

| Case | Status | Decode/Convert | Overflow | Notes |
| --- | --- | --- | --- | --- |
| SPI | pass | sigrok decode pass, DSView DSL generated | raw=0, encode=0, psram=0 | 40 MHz capture, 8 PRLE frames, 3 mixed raw frames, final RLE mask `0x00fe`, raw mask `0x0001` |
| UART | pass | sigrok decode pass, DSView DSL generated | raw=0, encode=0, psram=0 | 40 MHz capture, 8 PRLE frames, all channels RLE in final frame |
| PWM | pass | DSView DSL generated | raw=0, encode=0, psram=0 | no protocol decoder; waveform file generated for visual inspection |

All three runnable protocol cases completed without PRLE raw queue overflow, encode overflow, PSRAM overflow, late callback count, USB stream claim failure, or USB transfer failure.

## Pending Protocol Coverage

The batch script records these cases but does not run them yet:

- I2C: `pending-source`. Local sigrok decoder exists (`i2c:scl=D0:sda=D1`), but firmware does not yet generate I2C test traffic.
- USB PD CC: `pending-source`. Local sigrok decoder exists (`usb_power_delivery:cc1=D0`), but needs BMC/CC waveform source or external PD fixture.
- DP AUX: `pending-decoder-source`. No local libsigrokdecode DP AUX decoder was found; still needs physical front-end and decoder path.
- MIPI LP: `pending-decoder-source`. No direct MIPI D-PHY LP decoder was found locally. The local `dsi` decoder is not a MIPI D-PHY LP decoder.

## Counter Case Status

The `counter` case is intentionally stricter now. It will fail while the D4 physical path remains bad.

Known blocker from Task3:

- GPIO30 -> GPIO43 / LA D4 is stuck high in static loopback.
- Counter12 analysis does not find the expected bit4 edge count on any D0..D15 channel.
- Because `--fail-on-errors` is now passed, the counter batch case will correctly fail until wiring/pad mapping is fixed.

## Conclusion

Task4 is usable for the currently runnable protocol sources:

- SPI PRLE capture + sigrok decode + DSView conversion works.
- UART PRLE capture + sigrok decode + DSView conversion works.
- PWM PRLE capture + DSView conversion works.

Remaining Task4 work is source/decoder expansion, not the PRLE capture path:

1. Fix the D4 loopback path before treating counter validation as pass/fail gate.
2. Add a firmware I2C waveform source.
3. Add USB PD BMC source or external PD fixture workflow.
4. Decide decoder strategy for DP AUX and MIPI LP.

