# 2026-06-16 SWD ACK-To-Data Gap Analysis

## Observation

User waveform measurements:

- Read IDCODE: ACK to first RDATA clock is about `1.43 us`.
- Write ABORT: ACK to post-ACK turnaround is about `220 ns`.

## Root Cause

These two measurements are not equivalent intervals in the current
`spi-reqack-*` implementation.

For read transfers, the current path is still split:

```text
CMD8 + turnaround + ACK
CPU wait/decode/route/start
RX32 data
GPIO parity
GPIO turnaround
```

So ACK to RDATA includes:

- GP-SPI request/ACK transaction completion polling.
- FIFO read and ACK bit decode.
- Optional RX32 shape selection.
- GPIO matrix switch from request/ACK SPI route to RX32 route.
- In the current build, RX32 can use the preconfigured SPI2 path, so the route
  changes from SPI3 request/ACK to SPI2 RX32.
- `GPSPIx.cmd.usr = 1` launch latency until the first RX32 clock appears.

For write transfers, the current path intentionally folds the post-ACK
turnaround into the request/ACK SPI transaction:

```text
CMD8 + turnaround + ACK + turnaround
CPU wait/decode/route/start
TX33 data+parity
```

Therefore the measured ACK-to-turnaround gap is hardware-emitted inside the
same SPI transaction. It does not include the CPU ACK decode or TX33 launch
cost. That is why it is much shorter.

## Code References

- `code/hbprobe/main/hbprobe_dap.c`
  - `hbprobe_swd_spi_reqack_transfer_fast()`
  - read shape:
    - dummy mode: `CMD8 + DUMMY1 + DIN3`
    - no-dummy mode: `CMD8 + DIN4`
  - write shape:
    - dummy mode: `CMD8 + DUMMY1 + DIN4`
    - no-dummy mode: `CMD8 + DIN5`
  - read data still launches a separate RX32 transaction after ACK decode.
  - write post-ACK turnaround is already included in the ACK transaction.

## Protocol Constraint

Official DAPLink/CMSIS-DAP keeps ACK decode before data handling. The
`DAP_SWD_Configure` value controls:

```text
turnaround = (value & 0x03) + 1
data_phase = (value & 0x04) ? 1 : 0
```

In official `SW_DP.c`, WAIT/FAULT only clocks dummy read/write data phases when
`data_phase` is enabled. With `data_phase = 0`, blindly clocking read data
after ACK would change protocol behavior for WAIT/FAULT responses.

## Optimization Direction

The large read gap can only be removed by merging more of the read transfer
into one SPI transaction:

- dummy mode candidate: `CMD8 + DUMMY1 + DIN36`
  - DIN bits: ACK3 + RDATA32 + parity1
- no-dummy candidate: `CMD8 + DIN37`
  - DIN bits: turnaround1 + ACK3 + RDATA32 + parity1

This should be added only as a vendor/test mode first. It is safe for throughput
benchmarking when the target reliably returns ACK OK. For production DAPLink
compatibility it must be gated by one of:

- `DAP_Data.swd_conf.data_phase == 1`, where extra data-phase clocks on
  WAIT/FAULT match CMSIS-DAP behavior.
- A proven policy that falls back to split ACK/data mode when data phase is not
  enabled.

## Next Measurement

Measure the write path interval that is equivalent to read ACK->RDATA:

```text
write ACK/post-turnaround end -> first WDATA clock
```

That interval should expose the remaining CPU decode + route + TX33 launch cost
and should be compared against the read `1.43 us` number.
