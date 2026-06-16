# 2026-06-16 SWD SPI Assist Phase Optimization Summary

## Goal

Reduce one `SWD_Transfer` latency by moving more SWD clocks into GP-SPI SIO
transactions, while keeping native CMSIS-DAP/DAPLink behavior unchanged until
vendor/test modes are proven by waveform capture.

## Constraints

- SWD is a single data line protocol. GP-SPI must use 3-line SIO, 1-bit data
  mode.
- The TRM unaligned byte rule is bus-width aligned. In 1-bit SIO mode, RX4,
  RX5, TX33, and RX34 are valid lengths. Do not enable DIO/QIO/OPI for these
  SWD experiments.
- ACK must be decoded before write data is driven. A full write transfer cannot
  be one blind TX transaction.
- In a read transfer, ACK is followed immediately by target-driven data. There
  is no second turnaround after ACK.
- Dummy as SWD turnaround is only acceptable if LA proves SWDIO is actually
  released through the GPIO matrix/peripheral-OE path.

## Preferred Routing Model

Keep the SWD pins in a dedicated SPI-assist route for the whole vendor-mode
transfer path:

- SWCLK stays routed to GP-SPI clock.
- SWDIO stays routed to GP-SPI SIO data.
- Direction changes should be reduced to the minimum OE/register writes.
- GP-SPI registers should be preinitialized for SWD and reused; do not run
  high-level IDF `spi_master` scheduling in the hot path.
- Shape changes should update only the required GP-SPI fields, not the full
  peripheral configuration.

## Request And ACK Shapes

Use SPI command phase for the 8-bit SWD request. This avoids treating request as
a normal MOSI data phase and allows a following DIN phase in the same user
transaction.

Preferred dummy-based shapes:

| Transfer | Shape | Notes |
| --- | --- | --- |
| Read request + ACK | `CMD8 + DUMMY1 + DIN3` | Dummy is SWD turnaround; DIN3 is ACK |
| Write request + ACK + TA | `CMD8 + DUMMY1 + DIN4` | DIN3 ACK plus one post-ACK turnaround |

Fallback no-dummy shapes if SWDIO is not high-Z during dummy:

| Transfer | Shape | Notes |
| --- | --- | --- |
| Read request + ACK | `CMD8 + DIN4` | Ignore DIN bit 0 as turnaround; decode bits 1..3 |
| Write request + ACK + TA | `CMD8 + DIN5` | Ignore DIN bit 0 and bit 4; decode bits 1..3 |

Do not use RX5 for read ACK. That would insert an extra clock before read data
and misalign the 32-bit read value.

## Data Phase Shapes

For read transfers after ACK OK:

- Use `DIN33` for 32 data bits plus parity.
- Optionally test `DIN34` to include the final read-to-host turnaround clock in
  SPI, if waveform confirms the target releases SWDIO correctly and the next
  transfer starts aligned.

For write transfers after ACK OK:

- Use `DOUT33` for 32 data bits plus parity.
- The ACK phase must finish first so ACK WAIT/FAULT can stop the write data
  phase.

## Expected Performance Improvements

The current measured costs in `dedic-spi-data34` show large gaps around the
phase boundaries:

- request end to turnaround/ACK path
- ACK OK to data RX launch
- data RX completion to FIFO read/parity/restore

The largest practical win should come from merging request, turnaround, and ACK
into one GP-SPI transaction and keeping the SIO route active. This removes one
GPIO-driven turnaround/ACK sequence and reduces IO-to-SPI route churn.

The remaining irreducible costs are:

- ACK decode branch before write data.
- GP-SPI `usr` launch and completion polling.
- FIFO read and bit unpack.
- Any required OE release/restore around SWDIO ownership changes.

## Test Order

1. Add vendor/test-only modes for the four request/ACK shapes above.
2. Start at 100 kHz or 1 MHz and capture SWCLK/SWDIO/marker.
3. Verify SWDIO ownership:
   - P4 drives request bits.
   - P4 releases SWDIO for turnaround.
   - H750 drives ACK.
   - No bus fight during dummy or ignored DIN turnaround bits.
4. Verify ACK bit positions against the dedicated-IO baseline.
5. Only then raise to 10, 20, 32, and 40 MHz.
6. Compare per-phase marker timing:
   - request
   - request-to-ACK transaction wait
   - ACK decode
   - data RX/TX launch
   - data RX/TX wait
   - FIFO read/unpack
   - parity encode/decode
   - final turnaround/restore

## Acceptance Criteria

- Vendor mode reads IDCODE repeatedly with stable ACK OK and correct value.
- Low-speed capture proves dummy or fallback DIN turnaround does not drive
  SWDIO from P4.
- SWD decode aligns with the ARM SWD phase order for both read and write.
- The optimized path reduces one read `SWD_Transfer` time versus current
  `dedic-spi-data34`.
- Native CMSIS-DAP behavior remains unchanged until these conditions are met.

## Next Code Step

Implement a vendor-mode shape selector:

- `req_ack_dummy_read`: `CMD8 + DUMMY1 + DIN3`
- `req_ack_rx4_read`: `CMD8 + DIN4`
- `req_ack_dummy_write`: `CMD8 + DUMMY1 + DIN4`
- `req_ack_rx5_write`: `CMD8 + DIN5`

Then run low-speed waveform captures before touching the production DAPLink
transfer path.
