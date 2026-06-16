# SWD SPI reqack split experiment - 2026-06-16

## Goal

Add an experimental vendor-selectable SWD mode without changing the default/native DAPLink path:

- `spi-reqack-split` mode id: `12`
- Request phase: standalone SPI TX8 transaction.
- ACK phase: standalone SPI RX4 transaction for turnaround + ACK.
- Keep `spi-reqack-dummy` as the known baseline (`CMD8 + DUMMY1 + DIN3` in one SPI transaction).

## Code changes

- Added `HBPROBE_SWD_IO_SPI_REQACK_SPLIT = 12`.
- Added `spi-reqack-split` to `code/hbprobe/tools/hbprobe_bulk.py`.
- Routed the new mode through `hbprobe_swd_spi_reqack_transfer_fast()`.
- Added an IRAM hot-path helper for TX8 request using RX/mode2 timing and SPI peripheral OE on SWDIO.
- Fixed `hbprobe_swd_spi_direct_rx()` route bookkeeping after it switches SWCLK back to GPIO.

Default mode remains `HBPROBE_SWD_IO_DEDICATED`; native DAPLink behavior is not changed unless the host explicitly selects the experimental mode.

## Build and flash

- Build: pass.
- Flash: pass on `COM23`.
- Image size: `0x93ac0`, app partition free space about 42%.

## Protocol benchmark results

Command form:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode <mode> --clock-khz 10000 --mode-clock-khz <freq> --iterations <n> --swd-request 0x02 --keep-mode --timeout-ms 5000
```

| Mode | SPI clock | Iterations | Result |
| --- | ---: | ---: | --- |
| `dedicated` | 10 MHz | 20 | 20 OK, IDCODE `0x6ba02477` |
| `spi-reqack-dummy` | 10 MHz | 20 | 20 OK, IDCODE `0x6ba02477` |
| `spi-reqack-dummy` | 26.666 MHz | 100 | 100 OK, IDCODE `0x6ba02477` |
| `spi-reqack-dummy` | 32 MHz | 100 | 100 protocol failures, last ACK `0x07` |
| `spi-reqack-split` | 10 MHz | 1000 | 0 OK, mostly protocol failures, last ACK `0x07` |
| `spi-reqack-split` | 26.666 MHz | 100 | 0 OK, mostly protocol failures, last ACK `0x07` |
| `spi-reqack-split` | 32 MHz | 100 | 0 OK, 100 protocol failures, last ACK `0x07` |

## Waveform evidence

Capture:

- SR: `skill/captures/swd_split_tx8mode2_10m_20260616_165315.sr`
- DSView: `skill/captures/swd_split_tx8mode2_10m_20260616_165315.dsl`
- Channels: `CH8=SWDIO`, `CH9=SWCLK`, `CH4=marker`
- Sample rate: 80 MHz
- Trigger: `CH9=r`

Important capture output:

```text
CH8: edges=0
CH9: edges=304
CH4: edges=0
```

This capture cannot prove SWDIO request/ACK placement because CH8 had no visible edge in the capture. It is likely CH8/SWDIO was still disconnected from the logic analyzer or held outside the configured threshold. The capture still confirms SWCLK activity, and the `.sr/.dsl` files are kept for manual inspection.

## Findings

1. The known combined transaction path (`spi-reqack-dummy`) is still valid up to 26.666 MHz and still fails at true 32 MHz. This matches the previous baseline.
2. Standalone request + standalone ACK (`spi-reqack-split`) does not work even at 10 MHz in the current implementation.
3. Changing the standalone request from the older TX/mode3 path to TX8 with `ck_out_edge=1` and peripheral OE did not recover ACK.
4. Because the split capture has no CH8 edges, the remaining failure cannot be assigned confidently to request bit order, SWDIO OE timing, RX4 sample phase, or target-side ACK behavior.

## Next steps

1. Reconnect/verify LA CH8 on SWDIO, then repeat a short `spi-reqack-split` capture at 10 MHz with 80 MHz sample rate.
2. Decode these exact bit windows from waveform:
   - standalone TX8 request
   - gap/release from TX8 end to RX4 start
   - RX4 turnaround + ACK
3. If request is correct but ACK is phase-shifted, add a temporary RX5 diagnostic that records both `(bits >> 1) & 7` and `(bits >> 2) & 7`.
4. If request is wrong, compare the standalone TX8 waveform against the known-good `spi-reqack-dummy` command phase before changing the native path.
5. Keep production/default DAPLink on dedicated GPIO until a vendor diagnostic mode is waveform-proven.

## CH8 reconnected retest

After reconnecting LA `CH8` to SWDIO, the split-mode capture was repeated with the host command using both `--skip-mode` and `--skip-dap-init`, so the capture window contains only one transfer and does not include SWD mode-set/SWJ initialization clocks.

Key capture:

- SR: `skill/captures/swd_split_txmode3_idcode_10m_nomodeset_20260616_171441.sr`
- DSView: `skill/captures/swd_split_txmode3_idcode_10m_nomodeset_20260616_171441.dsl`
- Channels: `CH8=SWDIO`, `CH9=SWCLK`, `CH4=marker`
- Sample rate: 80 MHz

Protocol decode:

```text
45-115 swd-1: read: IDCODE
628-648 swd-1: ack: NOREPLY
```

Edge/burst analysis:

```text
request bits=10100101 DP R A=0x0
ack=invalid_111
req_gap=6.425 us
```

The retest proves that the standalone TX/mode3 request phase can emit the correct IDCODE request after CH8 is connected and `--skip-mode` avoids mode-set clock artifacts. The failure is now after the request: target ACK is not observed.

Comparison capture:

- `skill/captures/swd_spireq_req00_10m_skipinit_20260616_171052.sr`
- This old `spi-req` path also emits a correct standalone request, but ACK is `NOREPLY`.

Conclusion:

`spi-reqack-split` is not a viable fast path in its current form because SWDIO is released by software only after the TX8 transaction completes. The target appears to require the request-to-turnaround/ACK transition to be handled without this software-late release. The working `spi-reqack-dummy` path keeps request, turnaround dummy clock, and ACK sampling inside one SPI transaction, so SWDIO OE changes under peripheral control instead of after CPU polling.

Engineering direction:

- Do not merge standalone TX8 + later RX4 into the native DAPLink path.
- Keep using a single SPI transaction for request + turnaround + ACK (`spi-reqack-dummy` style).
- For true 32 MHz work, focus on fixing the combined command/dummy/MISO timing or a hardware-controlled OE phase, not on software-split TX/RX.
- The probe was restored to `dedicated` 10 MHz after the test.
