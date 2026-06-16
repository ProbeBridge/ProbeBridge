# LA Protocol Batch Test Harness - 2026-06-16

Base commit: `f50b60c la: add counter gap validation tools`

## Scope

Task 4 adds a batch runner for protocol waveform capture and sigrok/DSView validation. The board was not available for live protocol capture after Task 3 because it remained off USB after ROM/download-mode recovery attempts, so this task implemented and dry-ran the repeatable harness.

## Files Changed

- `skill/la_protocol_batch_test.py`
  - Starts a P4 hardware pattern source.
  - Captures via `la-parlio-rle-psram-bench` direct-internal-pair stream.
  - Writes `.prle.bin` and `.sr`.
  - Runs sigrok decoders where available.
  - Runs `skill/la_counter_gap_analyze.py` for counter continuity.
  - Writes `manifest.json` with runnable and pending protocol status.

## Runnable Cases

| Protocol | P4 source | LA channel mapping | Validation |
|---|---|---|---|
| SPI | `la-hw-pattern-start --hw-kind spi` | D0=CS#, D1=SCLK, D2=MOSI, D3=LOW | `sigrok-cli -P spi:cs=D0:clk=D1:mosi=D2` |
| UART | `la-hw-pattern-start --hw-kind uart` | D0=UART TX | `sigrok-cli -P uart:rx=D0:baudrate=<baud>` |
| Counter | `la-hw-pattern-start --hw-kind counter` | D0..D3=4-bit counter | `skill/la_counter_gap_analyze.py` |
| PWM | `la-hw-pattern-start --hw-kind pwm` | D0=base, D1=base/2, D2=base/4, D3=base/8 | edge/run inspection, no protocol decoder |

## Pending Cases

| Protocol | Local decoder status | Blocking item |
|---|---|---|
| I2C | sigrok `i2c` exists | HBProbe firmware does not yet generate I2C test traffic |
| USB PD CC | sigrok `usb_power_delivery` exists | Needs BMC/CC waveform source or external PD fixture |
| DP AUX | no local DP AUX decoder found | Needs physical front-end and decoder path |
| MIPI LP | no direct MIPI D-PHY LP decoder found | Needs LP-DP/LP-DN source and decoder; local `dsi` decoder is unrelated lighting DSI |

## Dry Run

Command:

```bash
skill/la_protocol_batch_test.py --dry-run \
  --output-dir capture/la_protocol_batch_20260616_dryrun \
  --protocol spi --protocol uart --protocol counter \
  --protocol i2c --protocol usb_pd --protocol dp_aux --protocol mipi_lp
```

Result:

- Manifest written: `capture/la_protocol_batch_20260616_dryrun/manifest.json`
- SPI/UART/counter commands expand correctly.
- I2C/USB PD/DP AUX/MIPI LP are explicitly recorded as pending rather than silently skipped.

Example generated SPI command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start --hw-kind spi --spi-clock-hz 1000000
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair --sample-rate-hz 40000000 \
  --target-bytes 1048576 --payload-bytes 196608 \
  --psram-buffer-bytes 8388608 --stream-usb --stream-ep-count 2 \
  --prle-output capture/la_protocol_batch_20260616_dryrun/spi.prle.bin \
  --sr-output capture/la_protocol_batch_20260616_dryrun/spi.sr
sigrok-cli -i capture/la_protocol_batch_20260616_dryrun/spi.sr \
  -P spi:cs=D0:clk=D1:mosi=D2 --protocol-decoder-samplenum
```

## Hardware Status

No live protocol capture was run in this task. The board needs a physical reset/power cycle after the ROM/download-mode state from Task 3. Once it re-enumerates as CMSIS-DAP, the same script can run without `--dry-run`.

## Next

1. Power-cycle/reset the board.
2. Re-run the batch script without `--dry-run`.
3. Add firmware I2C source on GPIO26/27 and include `sigrok-cli -P i2c:scl=D0:sda=D1`.
4. Add USB PD/DP AUX/MIPI LP tests only after the appropriate physical waveform source/front-end exists.
