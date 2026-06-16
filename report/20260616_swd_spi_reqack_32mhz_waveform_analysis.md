# SWD SPI ReqAck 32 MHz Waveform Analysis

Date: 2026-06-16

## Scope

Analyze why `spi-reqack-dummy` fails to read H750 `IDCODE` at true 32 MHz.
This report uses sigrok SWD decode first, then edge-level timing checks.

No firmware timing fix was applied in this step.

## Captures

Failing 32 MHz case:

- `skill/captures/swd_reqack_dummy_32m_fail_250m_20260616_161054.sr`
- `skill/captures/swd_reqack_dummy_32m_fail_250m_20260616_161054.dsl`
- `skill/captures/swd_reqack_dummy_32m_fail_250m_20260616_161054.swd.txt`
- `skill/captures/swd_reqack_dummy_32m_fail_250m_20260616_161054.reqack.json`

Passing 26.666 MHz comparison:

- `skill/captures/swd_reqack_dummy_26666k_pass_250m_20260616_161302.sr`
- `skill/captures/swd_reqack_dummy_26666k_pass_250m_20260616_161302.dsl`
- `skill/captures/swd_reqack_dummy_26666k_pass_250m_20260616_161302.swd.txt`
- `skill/captures/swd_reqack_dummy_26666k_pass_250m_20260616_161302.reqack.json`

Capture settings:

- Channels: CH8 = SWDIO, CH9 = SWCLK
- Trigger: CH9 rising
- Samplerate: 250 MHz, about 8x the intended 32 MHz SWCLK
- Threshold: 1.4 V

## Sigrok Decode

32 MHz failing capture:

```text
2646636-2651519 swd-1: read: R AP8
2651528-2651541 swd-1: ack: ERROR
2651550-2656395 swd-1: read: R AP8
2656405-2656417 swd-1: ack: ERROR
```

26.666 MHz passing capture:

```text
2739419-2739774 swd-1: read: IDCODE
2739786-2739801 swd-1: ack: OK
2739809-2741152 swd-1: data: 0x6ba02477
2741177-2742850 swd-1: read: IDCODE
2742862-2742877 swd-1: ack: OK
2742885-2744213 swd-1: data: 0x6ba02477
2744238-2745831 swd-1: read: IDCODE
2745843-2745858 swd-1: ack: OK
2745865-2747193 swd-1: data: 0x6ba02477
```

The failure point is before the RX34 data phase. The target does not return a
valid ACK for T0.

## Edge-Level Analysis

Added `skill/analyze_swd_reqack_edges.py` to find T0 transactions where the
first SWCLK high time is stretched and the following clocks are fast. This
matches the current `CMD8 + DUMMY1 + DIN3` waveform shape.

Commands:

```text
python skill\analyze_swd_reqack_edges.py skill\captures\swd_reqack_dummy_32m_fail_250m_20260616_161054.sr --json-output skill\captures\swd_reqack_dummy_32m_fail_250m_20260616_161054.reqack.json
python skill\analyze_swd_reqack_edges.py skill\captures\swd_reqack_dummy_26666k_pass_250m_20260616_161302.sr --json-output skill\captures\swd_reqack_dummy_26666k_pass_250m_20260616_161302.reqack.json
```

32 MHz failing T0:

```text
first=2646274 first_gap=1224.0ns fast_med=24.0ns
req=0x24 DP R A=0x0 valid=False
ack=111 invalid_111
bits=001001001111
dio_edge_delay=24.0ns
```

26.666 MHz passing T0:

```text
first=2739419 first_gap=1240.0ns fast_med=30.0ns
req=0xa5 DP R A=0x0 valid=True
ack=100 OK
bits=101001011100
dio_edge_delay=0.0ns
```

Interpretation:

- Expected DP IDCODE request is `0xa5`, LSB first:
  `1 0 1 0 0 1 0 1`.
- The passing capture starts T0 with the valid request `0xa5`; ACK samples as
  physical `100`, which is logical SWD ACK OK in this decoder orientation.
- The failing 32 MHz capture starts T0 as `0x24`; the start bit is sampled as
  `0`.
- In the failing capture, SWDIO rises about 24 ns after the first SWCLK rising
  edge. That violates the target's request-bit setup point.
- After an invalid request, the target does not drive a valid ACK; the line is
  observed as `111`, matching the firmware `last_ack=0x07`.

The absolute fast-period values from the 250 MHz capture are quantized and
should not be treated as the final physical SWCLK frequency measurement. The
important evidence is bit order and SWDIO/SWCLK relative timing.

## Drive Strength Check

The P4 SWD pads are already configured for maximum GPIO drive:

- `code/hbprobe/main/hbprobe_dap.c`
  - GPIO7 / SWCLK: `gpio_set_drive_capability(PIN_SWCLK_GPIO, GPIO_DRIVE_CAP_3)`
  - GPIO8 / SWDIO: `gpio_set_drive_capability(PIN_SWDIO_GPIO, GPIO_DRIVE_CAP_3)`

ESP-IDF GPIO on this target exposes drive capability; I did not find an
additional STM32-style output speed/slew-rate field in the current code path.

Therefore the current 32 MHz failure is not primarily caused by pad drive being
left at a weak setting. It is a digital timing/phase problem: SWDIO is not
stable before the SWCLK rising edge used by the H750 to sample request bits.

## Code-Level Cause Candidate

The pure TX path is configured as mode 3 and is documented in code as matching
the DAPLink write-bit behavior:

```text
SPI mode 3 keeps SWDIO stable for the target's rising-edge sample point
```

However, the combined `REQ_ACK_DUMMY4` shape is built from the RX user register:

```text
s_swd_spi_tx_user_reg: ck_out_edge = 0, usr_mosi = 1
s_swd_spi_rx_user_reg: ck_out_edge = 1, usr_mosi = 0, usr_miso = 1
REQ_ACK_DUMMY4 uses s_swd_spi_rx_user_reg, then enables command/dummy/miso
```

This means the command/request phase in the combined transaction is not using
the proven TX timing mode. The waveform matches that: command bits change too
late relative to SWCLK rising at true 32 MHz.

## Recommended Next Fix

1. Add an experimental T0 variant that uses TX timing for the 8-bit request,
   then switches to RX timing only for turnaround/ACK. The simplest validation
   variant is two transactions:
   - `TX8` request with mode-3 timing.
   - `RX4` or `DUMMY1 + RX3` for turnaround/ACK.
2. If the two-transaction variant passes 32 MHz, attempt a one-transaction
   command+dummy+miso variant that keeps request output on the TX edge while
   preserving correct ACK sample timing.
3. Before launching SPI T0, force SWDIO high early enough for the start bit and
   verify by LA that the first request bit has positive setup before SWCLK
   rising. This may reduce the first-bit failure but does not replace fixing
   the command phase edge.
4. Re-capture both 26.666 MHz and 32 MHz after the change and require:
   - sigrok decodes `read: IDCODE`
   - ACK decodes OK
   - edge script reports `req=0xa5 ... valid=True`

## Verification Notes

- `python -c compile(...)` syntax check passed for
  `skill/analyze_swd_reqack_edges.py`.
- `python -m py_compile` could not be used because the environment denied
  `.pyc` rename/write under `skill\__pycache__`, `G:\tmp`, and workspace
  `.tmp`. This is a pycache write-permission issue, not a script syntax issue.
