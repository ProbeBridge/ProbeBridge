# SWD SPI Assist High Clock Retest - 2026-06-15

## Scope

Goal: verify whether raising the experimental SPI-assisted SWD data phase can beat the current dedicated-IO SWD path.

No native DAPLink/CMSIS-DAP behavior was changed. The only code change is in the host benchmark tool:

- `code/hbprobe/tools/hbprobe_bulk.py`
- Added `--mode-clock-khz` for `swd-bench-transfer-generic`.

This allows the benchmark to keep the CMSIS-DAP/SWD adapter clock at 10 MHz for target initialization, then switch only the experimental SWD I/O mode clock to a higher value before running the vendor benchmark transfer.

## Bench Command Pattern

Example:

```text
python code/hbprobe/tools/hbprobe_bulk.py swd-bench-transfer-generic --mode dedic-spi-data34 --clock-khz 10000 --mode-clock-khz 32000 --iterations 500 --swd-request 0x02
```

The tool sequence with `--mode-clock-khz` is:

1. Set SWD I/O mode to `dedicated` at `--clock-khz`.
2. Run normal DAP/SWD init at `--clock-khz`.
3. Switch to the requested experimental mode at `--mode-clock-khz`.
4. Run the vendor single-transfer benchmark.
5. Restore `dedicated` unless `--keep-mode` is specified.

## Results

Reference dedicated path:

| Mode | Adapter kHz | Mode kHz | Result | Last data | Avg cycles | Avg ns |
| --- | ---: | ---: | --- | --- | ---: | ---: |
| dedicated | 10000 | 10000 | 1000/1000 OK | `0x6ba02477` | 1733.081 | 4814.1 |

SPI-assisted data phase retest:

| Mode | Adapter kHz | SPI mode kHz | Result | Last data | Avg cycles | Avg ns | Verdict |
| --- | ---: | ---: | --- | --- | ---: | ---: | --- |
| dedic-spi-data32 | 10000 | 24000 | 1000/1000 OK | `0x6ba02477` | 2417.588 | 6715.5 | Stable, slower than dedicated |
| dedic-spi-data33 | 10000 | 24000 | 1000/1000 OK | `0x6ba02477` | 2417.766 | 6716.0 | Stable, slower than dedicated |
| dedic-spi-data34 | 10000 | 24000 | 1000/1000 OK | `0x6ba02477` | 2417.862 | 6716.3 | Stable, slower than dedicated |
| dedic-spi-data34 | 10000 | 26000 | 500/500 OK | `0x6ba02477` | 2349.282 | 6525.8 | Stable, slower than dedicated |
| dedic-spi-data34 | 10000 | 28000 | 500/500 OK | `0x6ba02477` | 2343.730 | 6510.4 | Stable, slower than dedicated |
| dedic-spi-data34 | 10000 | 30000 | 0/500 ACK OK | `0x6b800077` | 2318.796 | 6441.1 | Invalid |
| dedic-spi-data34 | 10000 | 32000 | 500/500 OK | `0x6ba02477` | 2343.342 | 6509.3 | Stable, slower than dedicated |
| dedic-spi-data34 | 10000 | 36000 | ACK OK, wrong data | `0xd74048ef` | 2182.766 | 6063.2 | Invalid |
| dedic-spi-data34 | 10000 | 40000 | ACK OK, wrong data | `0xd74048ef` | 2198.447 | 6106.8 | Invalid |
| dedic-spi-data34 | 10000 | 80000 | 1 OK / 299 protocol | `0x00000000` | 1914.743 | 5318.7 | Invalid |

Raw logs:

- `skill/captures/swd_spi_assist_mode_clock_retest_20260615.json`
- `skill/captures/swd_spi_assist_mode_clock_fine_sweep_20260615.json`

## Waveform Evidence

Capture:

- `skill/captures/swd_mixed_dedic_spi_data34_spi32m_10m_iter10_250m_20260615_184618.sr`
- `skill/captures/swd_mixed_dedic_spi_data34_spi32m_10m_iter10_250m_20260615_184618.dsl`
- `skill/captures/swd_mixed_dedic_spi_data34_spi32m_10m_iter10_250m_20260615_184618.swd.txt`
- `skill/captures/swd_mixed_dedic_spi_data34_spi32m_10m_iter10_250m_20260615_184618.stage.txt`

Capture setup:

- Channels: `CH8=SWDIO`, `CH9=SWCLK`, `CH0=GPIO48 marker`, `CH3=GPIO32 stage`
- Trigger: `CH9=f`
- Threshold: `1.4-1.4 V`
- Sample rate: `250 MHz`
- Stimulus: 10 IDCODE reads, `dedic-spi-data34`, adapter 10 MHz, mode clock 32 MHz.

Sigrok SWD decode confirmed 10 IDCODE reads:

```text
read: IDCODE
ack: OK
data: 0x6ba02477
```

Stage/edge summary:

| Metric | Value |
| --- | ---: |
| Transfer windows | 10 |
| SWCLK edges per transfer | 46 |
| Transfer width median | 4660 ns |
| Transfer gap median | 636 ns |
| Request period median | 72 ns |
| Turnaround/ACK period median | 64 ns |
| SPI data period median | 32 ns |
| SPI data duty median | 62.5% |
| `ack_unpack_or_data_prep` width median | 2832 ns |
| `phase_turnaround_out_high` median | 2028 ns |

Note: `swd-status` reports `actual_khz=26666` for a 32 MHz mode request, while the external capture sees a 32 ns median data-phase period. For this retest, the verdict is based on the physical CH9 waveform plus SWD decode.

## Verification

- Host tool syntax check: `python -m py_compile code/hbprobe/tools/hbprobe_bulk.py`
- Firmware was not rebuilt for this retest; the flashed firmware already contains the experimental `dedic-spi-data32/33/34` modes from the previous SWD SPI assist work.
- Board was restored to `dedicated` SWD I/O mode after the high-clock status checks.

## Conclusion

Raising the current SPI-assisted data phase does not beat the dedicated-IO SWD path.

The highest useful tested point is `dedic-spi-data34` with a 32 MHz mode request: it reads IDCODE correctly but still needs about 2343 cycles per transfer, versus about 1733 cycles for pure dedicated IO.

The reason is not the 32-bit data clock itself. The waveform proves the data phase is accelerated. The remaining per-transfer overhead is dominated by:

- dedicated/SPI route switching,
- SPI transaction setup/start/wait/readback,
- return to dedicated output for parity/turnaround,
- software unpack/parity handling.

At 36/40 MHz the data is consistently shifted/wrong (`0xd74048ef` instead of `0x6ba02477`). At 80 MHz the transfer is mostly protocol failure. These cannot be counted as performance wins.

## Next Steps

To make SPI assist win, the unit of acceleration must be larger than a single 32-bit read-data phase.

Recommended paths:

1. Implement a single GP-SPI transaction shape that covers request + turnaround + ACK + data + parity where possible, then compare against dedicated.
2. If ACK turnaround prevents a single clean transaction, split at the minimum hardware boundary and keep the GPIO matrix route fixed between transfers.
3. Add input-delay/sample-phase tuning for 36/40/80 MHz to remove the one-bit shift before further speed claims.
4. Continue optimizing dedicated IO, because its current per-transfer latency is still lower than the mixed SPI path.
