# 2026-06-16 SWD SPI assist ACK timing report

## Scope correction

This report applies only to the pure SPI request/ACK experiments:
`spi-rx32`, `spi-reqack-rx`, and the disabled ACK4-on-SPI2 diagnostic branch.

It does not apply to the earlier passing mixed SPI assist modes
`dedic-spi-data32`, `dedic-spi-data33`, or `dedic-spi-data34`. Those modes keep
request, turnaround, ACK, parity, and idle handling on the dedicated GPIO SWD
path and only accelerate the read-data phase through GP-SPI.

The mixed path was reverified on 2026-06-16:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedic-spi-data34 --clock-khz 10000 --mode-clock-khz 32000 --iterations 500 --swd-request 0x02
ack ok/wait/fault/error/protocol=500/0/0/0/0 last_ack=0x01 last_data=0x6ba02477
```

See `report/20260616_swd_mixed_spi_assist_rebaseline.md` for the corrected
baseline and waveform evidence.

## Scope

This run continued the SWD SPI-assist benchmark on the ESP32-P4 HBProbe firmware.
The goal was to measure the fine-grained cost around ACK handling:

- wait for SPI done
- read SPI FIFO
- decode ACK
- switch GPIO matrix / SPI route
- launch RX32 transaction

The RX32 launch path could not be measured in this run because the current SPI
request/ACK variants do not receive an OK ACK from the H750 target. The report
therefore records the measured pre-RX32 timings and the waveform evidence that
the failure is at the SPI request -> turnaround/ACK boundary.

## Firmware State

- Built and flashed `code/hbprobe` successfully via ESP-IDF on COM23.
- Final flashed image size: `0x937c0` bytes.
- `HBPROBE_SWD_SPI_ACK4_ON_SPI2` is left disabled (`0`) in the final firmware so
  the failed ACK4-on-SPI2 experiment is not enabled by default.
- Native/default SWD mode remains dedicated GPIO.
- New fine marker instrumentation is kept in the `spi-reqack-*` vendor path and
  the disabled ACK4 diagnostic branch.

## How The Tested SPI Paths Transfer Bits

`spi-rx32`:

- GP-SPI3 sends the 8-bit SWD request (`TX8`).
- GPIO bitbang performs turnaround and ACK read.
- If ACK is OK, GP-SPI2 or GP-SPI3 performs the 32-bit data RX transaction.
- GPIO bitbang samples read parity and performs final turnaround/idle cycles.

`spi-reqack-rx`:

- One GP-SPI3 transaction sends the request and clocks the turnaround/ACK phase.
- The CPU waits for SPI done, reads the FIFO, and decodes ACK.
- If ACK is OK, RX32 is launched as a second SPI transaction.

ACK4-on-SPI2 diagnostic build:

- GP-SPI3 sends `TX8`.
- GP-SPI2 receives 4 bits for turnaround + ACK.
- The CPU waits for SPI2 done, reads FIFO, decodes ACK, then would launch RX32.
- This remains disabled by default because the measured ACK was still `0x07`.

## Command Evidence

Baseline dedicated path:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedicated --clock-khz 1000 --iterations 1 --swd-request 0x02 --keep-mode
ack ok/wait/fault/error/protocol=1/0/0/0/0 last_ack=0x01 last_data=0x6ba02477
```

Dedicated at 10 MHz:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedicated --clock-khz 10000 --iterations 5 --swd-request 0x02 --keep-mode
ack ok/wait/fault/error/protocol=5/0/0/0/0 last_ack=0x01 last_data=0x6ba02477
```

SPI assist failures:

```text
spi-rx32 1 MHz:  ack ok/wait/fault/error/protocol=0/0/0/0/5 last_ack=0x07
spi-rx32 10 MHz: ack ok/wait/fault/error/protocol=0/0/0/0/5 last_ack=0x07
spi-byte 1 MHz:  ack ok/wait/fault/error/protocol=0/0/0/0/5 last_ack=0x00
spi-reqack-rx:   ack ok/wait/fault/error/protocol=0/0/0/0/5 last_ack=0x07
```

## Waveform Evidence

All captures were converted to DSView `.dsl` files.

| Capture | Mode | Decoder result | Key timing |
| --- | --- | --- | --- |
| `skill/captures/swd_reqack_rx_txphase_1m_ch8trig_20260616_122641.sr` | `spi-reqack-rx` | `read: IDCODE`, `ack: NOREPLY` | `reqack_spi_wait=14.250us`, FIFO read `350ns`, ACK decode `330ns`, ACK-last-rise to SPI-done tail `2.000us` |
| `skill/captures/swd_spi_rx32_ack4_1m_after_swdio_gpio_release_20260616_123043.sr` | ACK4-on-SPI2 diagnostic | `read: IDCODE`, `ack: NOREPLY` | TX8->ACK4 preload `3.100us`, route to SPI2 `1.130us`, ACK4 wait `6.210us`, FIFO read `350ns`, decode `1.650us`, ACK-last-rise to SPI-done tail `1.450us` |
| `skill/captures/swd_spi_rx32_final_macrooff_1m_ch8trig_20260616_123746.sr` | final macro-off `spi-rx32` | `read: IDCODE`, `ack: NOREPLY` | CH3/CH4 markers absent in final state; SWCLK/SWDIO still show request followed by NOREPLY ACK |

Generated analysis files:

- `skill/captures/swd_reqack_rx_txphase_1m_ch8trig_20260616_122641.reqack_gap.txt`
- `skill/captures/swd_reqack_rx_txphase_1m_ch8trig_20260616_122641.reqack_gap.csv`
- `skill/captures/swd_spi_rx32_ack4_1m_after_swdio_gpio_release_20260616_123043.reqack_gap.txt`
- `skill/captures/swd_spi_rx32_ack4_1m_after_swdio_gpio_release_20260616_123043.reqack_gap.csv`

## Findings

1. The H750 target and physical SWD wiring are good. Dedicated GPIO reads DPIDR
   correctly at both 1 MHz and 10 MHz.

2. The SPI request waveform is decodable as `read: IDCODE`, but the target does
   not return ACK OK. The failure is therefore not USB/OpenOCD and not target
   power/reset; it is in the SPI-generated request/turnaround/ACK handoff.

3. ACK4-on-SPI2 did not solve the failure. It still decoded as ACK NOREPLY, so
   moving the ACK clocks to GP-SPI2 is not sufficient by itself.

4. The measured software tail after the last ACK clock is already large compared
   with the SWD bit time:
   - `spi-reqack-rx`: about `2.000us` from last ACK rise to SPI wait completion.
   - ACK4-on-SPI2: about `1.450us` from last ACK rise to SPI wait completion.

5. Because ACK is not OK, the RX32 route/launch/readout path did not execute in
   these captures. Any ACK->RDATA timing number would be invalid until the ACK
   handoff is fixed.

## Current Root-Cause Hypothesis

The issue is likely a mismatch between the GP-SPI-generated request/turnaround
sequence and the official DAPLink GPIO sequence, even though sigrok can decode
the request. The likely sub-causes are:

- SWDIO output-enable release timing after SPI `TX8`.
- SWCLK idle/first-edge/last-edge shape from GP-SPI versus `SW_WRITE_BIT()` and
  `SW_CLOCK_CYCLE()` in DAPLink.
- SPI mode / bit-order configuration creating a waveform that is decoder-valid
  but not target-accepted at the target sampling point.

## Next Steps

1. Capture a dedicated GPIO successful IDCODE frame and a `spi-rx32` failed
   frame with the same samplerate and threshold, then overlay:
   request bit cells, final request bit, turnaround clock, ACK drive window.

2. Add a vendor-only `spi-tx8-gpio-ack-min` test path with no marker toggles and
   no shape preload between `TX8` and GPIO turnaround/ACK, so the only variable
   is the SPI-generated request byte.

3. Sweep only the GP-SPI TX request mode (`mode 0/1/2/3`, `ck_out_edge`,
   `ck_idle_edge`) while keeping GPIO ACK/data handling identical to dedicated
   code. Stop when the target returns ACK OK, then reintroduce RX32.

4. Once ACK OK is restored, re-enable fine markers only after ACK and measure:
   ACK decode, GPIO->SPI route, RX32 launch, SPI wait tail, FIFO read/unpack,
   and parity sample.

5. Keep ACK4-on-SPI2 disabled by default until it passes the same ACK OK test.
