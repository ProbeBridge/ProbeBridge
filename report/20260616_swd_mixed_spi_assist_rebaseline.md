# 2026-06-16 SWD mixed SPI assist rebaseline

## Scope

This report corrects the 2026-06-16 SPI-assist interpretation after comparing
the current firmware against the earlier passing implementation.

The historical passing SPI assist mode was not pure `spi-rx32`. It was the mixed
mode:

- `dedic-spi-data32`
- `dedic-spi-data33`
- `dedic-spi-data34`

In those modes, request, turnaround, ACK, parity, and idle cycles remain on the
dedicated GPIO SWD path. Only the read-data phase is accelerated through GP-SPI.

The pure request/ACK SPI experiments (`spi-rx32`, `spi-reqack-rx`, ACK4-on-SPI2)
still fail to receive ACK OK, but that failure does not apply to the historical
mixed SPI assist path.

## Git baseline

Relevant commits:

| Commit | Meaning |
| --- | --- |
| `549f508` | High-clock mixed SPI assist retest. `dedic-spi-data34` at 32 MHz passed. |
| `a3196ed` | Version immediately before dedicated marker/time-cost instrumentation. |
| `9c9fa5d` | First commit adding dedicated marker timing instrumentation. |
| `5b251c4` | Current HEAD during this report. |

`a3196ed` is `9c9fa5d^`, which matches the requested reference point: the
version before adding dedicated IO time-cost measurement.

Diff from `a3196ed` to current HEAD in the SWD/DAP hot files:

```text
code/hbprobe/main/cmsis_dap/DAP_config.h |  28 ++-
code/hbprobe/main/cmsis_dap/SW_DP.c      | 115 +++++++--
code/hbprobe/main/hbprobe_dap.c          | 391 +++++++++++++++++++++++++++++--
code/hbprobe/main/hbprobe_dedicated_io.c |  20 +-
code/hbprobe/main/hbprobe_dedicated_io.h |  28 ++-
5 files changed, 521 insertions(+), 61 deletions(-)
```

The main functional distinction is that current HEAD has extra vendor-only test
modes and fine-grained marker instrumentation. Native/default DAPLink SWD still
uses the dedicated GPIO path.

## Current HEAD verification

Command:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedic-spi-data34 --clock-khz 10000 --mode-clock-khz 32000 --iterations 500 --swd-request 0x02
```

Result:

```text
request=0x02 iterations=500 status=0x00000000 timer=360000000Hz
ack ok/wait/fault/error/protocol=500/0/0/0/0 last_ack=0x01 last_data=0x6ba02477
io_mode=9 dedicated=1 fast_clock=0 turnaround=1 idle=0
total avg_cycles=2040.532 min_cycles=1998 max_cycles=3672
total avg_ns=5668.1 min_ns=5550.0 max_ns=10200.0
```

This proves the current HEAD still has a working mixed SPI assist path for DPIDR
readback.

## Waveform evidence

New capture:

- `skill/captures/swd_dedic_spi_data34_current_head_32m_iter10_ch8trig_20260616_134300.sr`
- `skill/captures/swd_dedic_spi_data34_current_head_32m_iter10_ch8trig_20260616_134300.dsl`
- `skill/captures/swd_dedic_spi_data34_current_head_32m_iter10_ch8trig_20260616_134300.swd.txt`
- `skill/captures/swd_dedic_spi_data34_current_head_32m_iter10_ch8trig_20260616_134300.stage_ch3_transfer.txt`
- `skill/captures/swd_dedic_spi_data34_current_head_32m_iter10_ch8trig_20260616_134300.stage_ch3_transfer.csv`

Capture setup:

- Samplerate: 250 MHz
- Threshold: 1.4 V
- Trigger: CH8 falling edge
- CH8: SWDIO
- CH9: SWCLK
- CH3: current transfer envelope
- CH4: fine stage marker pulses

Sigrok SWD decode confirmed 10 IDCODE reads:

```text
read: IDCODE
ack: OK
data: 0x6ba02477
```

Current stage summary:

| Metric | Current HEAD |
| --- | ---: |
| Transfer windows | 10 |
| Stage pulses per transfer | 9 |
| SWCLK rising edges per transfer | 46 |
| Transfer width median | 4202 ns |
| Transfer gap median | 412 ns |
| Request period median | 78 ns |
| Turnaround/ACK period median | 60 ns |
| SPI data period median | 32 ns |
| `io_to_spi_launch` width median | 584 ns |
| `rdata_spi_wait` width median | 1276 ns |
| `spi_to_io_fifo_route` width median | 432 ns |
| `data_unpack` width median | 216 ns |
| `parity_decode` width median | 36 ns |
| `turnaround_out_restore` width median | 72 ns |

Historical capture from `549f508`:

- `skill/captures/swd_mixed_dedic_spi_data34_spi32m_10m_iter10_250m_20260615_184618.sr`
- `skill/captures/swd_mixed_dedic_spi_data34_spi32m_10m_iter10_250m_20260615_184618.stage.txt`

Historical summary:

| Metric | Historical `549f508` |
| --- | ---: |
| Transfer windows | 10 |
| Stage pulses per transfer | 2 |
| SWCLK rising edges per transfer | 46 |
| Transfer width median | 4660 ns |
| Transfer gap median | 636 ns |
| Request period median | 72 ns |
| Turnaround/ACK period median | 64 ns |
| SPI data period median | 32 ns |
| `ack_unpack_or_data_prep` width median | 2832 ns |

The marker schemes are not identical, so the stage names cannot be compared
one-to-one. The important comparison is that both captures decode valid IDCODE
reads and both show the read-data phase running at a 32 ns SWCLK period.

## Correction to previous report

`report/20260616_swd_spi_assist_ack_timing.md` is valid only for the pure SPI
request/ACK experiments:

- `spi-rx32`
- `spi-reqack-rx`
- ACK4-on-SPI2 diagnostic path

It must not be read as a failure report for `dedic-spi-data32/33/34`.

## Findings

1. The user's observation was correct: using the normal OpenOCD/benchmark flow
   still produces valid SWD waveforms because it does not depend on the failed
   pure request/ACK SPI experiment.

2. The current correct mixed path is still functional on HEAD:
   `dedic-spi-data34`, adapter 10 MHz, SPI data phase 32 MHz, 500/500 OK.

3. The earlier passing implementation is committed. The main reference commits
   are `549f508` for the high-clock retest and `a3196ed` for the state before
   dedicated marker timing instrumentation.

4. Current bottlenecks for mixed SPI assist are still outside the 32-bit data
   clock itself:
   - GPIO/SPI route switch and launch
   - SPI wait/FIFO read
   - data unpack and parity handling
   - return to GPIO for parity/turnaround

5. Pure SPI request/ACK modes remain experimental and failing. They should stay
   vendor-only and must not be merged into the native DAPLink SWD path until
   they match the official DAPLink SWD waveform at the request/turnaround/ACK
   boundary.

## Next steps

1. Use `dedic-spi-data34` as the SPI-assist baseline, not `spi-rx32`.
2. If comparing against the pre-marker version, use `a3196ed` or the capture
   from `549f508`.
3. Keep native/default DAPLink behavior on the known-good dedicated GPIO path.
4. Continue optimization by reducing mixed-mode route/launch/wait overhead, with
   LA captures after each change.
