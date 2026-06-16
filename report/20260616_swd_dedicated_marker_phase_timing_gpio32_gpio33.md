# 2026-06-16 SWD Phase Timing Markers On GPIO32/GPIO33

## Goal

Move SWD timing markers away from GPIO45/GPIO48 to avoid LA and board-level conflicts, then measure explicit SWD transfer phase costs:

- request
- turnaround + ACK sampling
- ACK decode
- IO -> SPI launch
- read data SPI wait
- SPI -> IO restore / FIFO read
- data unpack
- parity decode
- turnaround/output restore

## Pin Mapping

- GPIO32 / LA CH3: whole `SWD_Transfer` envelope.
- GPIO33 / LA CH4: sequential phase pulses.
- SWDIO / LA CH8: GPIO8.
- SWCLK / LA CH9: GPIO7.

Dedicated GPIO bundle remains four lines only:

- dedicated CH0: SWCLK GPIO7
- dedicated CH1: SWDIO GPIO8
- dedicated CH2: marker GPIO33
- dedicated CH3: transfer envelope GPIO32

GPIO6 nRESET stays normal GPIO.

## Code Changes

- `PIN_SWD_STAGE_GPIO` moved to GPIO32.
- `PIN_SWD_MARKER_GPIO` moved to GPIO33.
- `SWD_TransferDedicSpiData32()` now emits CH4 marker pulses for read-transfer phases.
- `hbprobe_swd_spi_bits_in_dedicated()` emits marker pulses around IO->SPI route, SPI RX wait, SPI->IO/FIFO read, and data unpack.
- `SWD_TransferFastNoDelay()` has benchmark-gated marker support for write/read fallback paths. It only emits CH3/CH4 markers when `s_swd_bench_phase_active` is set by the vendor benchmark command, so normal Keil/OpenOCD DAP traffic is not marked.
- `skill/analyze_swd_stages.py` stage names were updated to the explicit phase names above.

## Build And Flash

- Build: passed.
- Flash to COM23: passed.
- Final image size: `0x93170`.

## GPIO Visibility Check

GPIO32 and GPIO33 were verified externally before SWD capture:

- `skill/captures/gpio32_ch3_square_1khz_20260616_102741.sr`
- `skill/captures/gpio33_ch4_square_1khz_20260616_102756.sr`

Both produced visible 1 kHz square waves on the expected LA channels.

## Read Transfer Capture

Command:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedic-spi-data34 --clock-khz 10000 --mode-clock-khz 32000 --iterations 5 --swd-request 0x02 --keep-mode
```

Functional result:

```text
ack ok/wait/fault/error/protocol=5/0/0/0/0
last_ack=0x01
last_data=0x6ba02477
```

Capture files:

- `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.sr`
- `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.dsl`
- `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.swd.txt`
- `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.stage_ch4.txt`
- `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.stage_ch4.csv`
- `skill/captures/swd_dedic4_ch3_ch4_phase_read_spi34_32m_iter5_20260616_103130.steady_summary.txt`

The first setup transfer and first post-setup transfer had large outliers. The table below uses the four stable IDCODE read transfers.

| Phase | Min | Median | Max |
| --- | ---: | ---: | ---: |
| request | 600.0 ns | 618.0 ns | 644.0 ns |
| turnaround + ACK sampling | 324.0 ns | 328.0 ns | 352.0 ns |
| ACK decode | 24.0 ns | 24.0 ns | 24.0 ns |
| IO -> SPI launch | 560.0 ns | 582.0 ns | 664.0 ns |
| read data SPI wait | 1232.0 ns | 1266.0 ns | 1276.0 ns |
| SPI -> IO restore / FIFO read | 424.0 ns | 432.0 ns | 448.0 ns |
| data unpack | 212.0 ns | 220.0 ns | 228.0 ns |
| parity decode | 44.0 ns | 46.0 ns | 56.0 ns |
| turnaround/output restore | 64.0 ns | 64.0 ns | 64.0 ns |

Interpretation:

- The largest measured read-path costs are SPI RX wait (~1.27 us), IO->SPI launch (~0.58 us), and SPI->IO/FIFO route (~0.43 us).
- ACK decode itself is not the bottleneck at ~24 ns.
- Parity decode is also small at ~46 ns.
- Request generation plus 8 SWD clocks is ~0.62 us in the current dedicated GPIO path.

## Write Transfer Status

Write-path marker support was added in the benchmark-gated `SWD_TransferFastNoDelay()` fallback, including request, ACK decode, turnaround/output restore, parity encode, and GPIO write-data pulses.

However, quick raw write probes using DP SELECT/ABORT-style requests returned protocol response `0x07` instead of ACK OK:

```text
request=0x08 write_data=0x00000000 -> last_ack=0x07
request=0x00 write_data=0x00000000 -> last_ack=0x07
```

No write timing table is reported from those failed ACK captures. Next write timing should use a known-good CMSIS-DAP command sequence or a safer vendor helper that performs the same initialization sequence as the normal DAP transfer queue before issuing a validated write.

## Conclusion

GPIO32/33 markers are usable and produce clear CH3/CH4 waveform evidence. The read-side SPI assist timing is now explicitly decomposed. The next optimization target is not ACK decode or parity decode; it is the route/launch and post-SPI restore path around the SPI data phase.
