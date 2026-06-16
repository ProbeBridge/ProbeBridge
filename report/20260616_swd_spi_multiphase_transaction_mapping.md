# 2026-06-16 SWD mapping to GP-SPI multi-phase transactions

## Scope

Evaluate how ESP32-P4 GP-SPI multi-phase transactions can cover SWD timing.

This is based on the current project implementation and earlier local TRM/IDF
findings:

- `code/hbprobe/main/hbprobe_dap.c`
- `report/20260616_swd_pure_spi_mode_implementation.md`
- `report/20260616_swd_spi_dummy_rx5_feasibility.md`
- `report/20260616_swd_spi_assist_phase_optimization_summary.md`

No firmware behavior is changed by this report.

## GP-SPI capability relevant to SWD

The useful GP-SPI master phases are:

```text
command -> address -> dummy -> data
```

For SWD, use 3-line SIO, half-duplex, 1-bit data mode:

- `sio = 1`
- `doutdin = 0`
- `dummy_out = 0`
- `usr_dummy_idle = 0`
- TX/request uses the already validated SPI mode 3 mapping.
- RX/read uses the already validated SPI mode 2 mapping.

The command phase can emit the 8-bit SWD request. The dummy phase can generate
turnaround clocks if LA proves SWDIO is really released through the GPIO matrix
and peripheral OE path. The data phase can then be RX or TX.

Important limitation:

GP-SPI does not give a useful "RX then conditional TX" state machine in one
transaction. SWD write transfers need ACK decoded before WDATA is driven, so a
write transfer must be split at ACK.

## SWD phase order

Read transfer:

```text
host request(8)
turnaround(1)
target ACK(3)
target RDATA(32)
target parity(1)
turnaround back to host(1)
idle cycles, optional
```

Write transfer:

```text
host request(8)
turnaround(1)
target ACK(3)
turnaround back to host(1)
host WDATA(32)
host parity(1)
idle cycles, optional
```

Line reset / SWJ sequence:

```text
host drives SWDIO, host clocks N bits
```

## Best read-transfer mapping

### One transaction read, preferred performance path

```text
CMD8(request) + DUMMY1(turnaround) + DIN36(ACK3 + RDATA32 + parity)
```

Optional variant:

```text
CMD8(request) + DUMMY1(turnaround) + DIN37(ACK3 + RDATA32 + parity + final turnaround)
```

Pros:

- ACK to RDATA has no CPU, GPIO, or transaction-launch gap.
- SWCLK is continuous from request through read data.
- GPIO matrix route can remain in GP-SPI SIO mode for the whole wire-critical
  part of the transfer.
- It eliminates the current expensive ACK OK -> RX32 launch boundary.

Cons and risks:

- ACK is only known after the data clocks have already been emitted.
- This is protocol-safe only if CMSIS-DAP `data_phase` behavior accepts dummy
  data clocks after WAIT/FAULT, or if the workload is constrained to known-OK
  transfers. For production DAPLink compatibility, WAIT/FAULT behavior must be
  validated.
- Dummy high-Z must be proven by LA. Register configuration says it should work,
  but the GPIO matrix/peripheral-OE behavior must be observed externally.
- `USER2.usr_command_value` changes for every request, so the command register
  still needs a per-transfer update.

No-dummy fallback if dummy does not release SWDIO:

```text
CMD8(request) + DIN37(turnaround + ACK3 + RDATA32 + parity)
CMD8(request) + DIN38(turnaround + ACK3 + RDATA32 + parity + final turnaround)
```

In this fallback, DIN bit 0 is ignored as the first turnaround bit.

### Two transaction read, safer protocol path

```text
T0: CMD8(request) + DUMMY1(turnaround) + DIN3(ACK)
T1: DIN33(RDATA32 + parity)
```

Optional final-turnaround variant:

```text
T1: DIN34(RDATA32 + parity + final turnaround)
```

Pros:

- CPU can decode ACK before deciding whether to receive data.
- Correct handling of WAIT/FAULT is easier.
- Similar to the existing `spi-reqack-*` plus RX32/RX33/RX34 direction.

Cons:

- There is still an ACK decode + SPI launch gap between ACK and RDATA.
- It cannot match the continuous wire timing of the one-transaction read path.

## Best write-transfer mapping

### Minimum transaction count

```text
T0: CMD8(request) + DUMMY1(turnaround) + DIN4(ACK3 + write-turnaround)
T1: DOUT33(WDATA32 + parity), only if ACK == OK
```

No-dummy fallback:

```text
T0: CMD8(request) + DIN5(turnaround + ACK3 + write-turnaround)
T1: DOUT33(WDATA32 + parity), only if ACK == OK
```

This is the best practical mapping. A single blind write transaction is not
acceptable because SWD requires ACK to be checked before the probe drives WDATA.
If the target returns WAIT/FAULT, driving WDATA would violate the protocol and
can create line contention or state misalignment.

## Line reset and SWJ/SWD sequence mapping

Line reset:

```text
DOUT50 or DOUT64 of all 1 bits
```

SWJ switch sequence:

```text
DOUTN(sequence bits), split only if N exceeds the local direct-buffer limit
```

`SWD_Sequence` output mode:

```text
DOUTN(swdo bits)
```

`SWD_Sequence` input mode:

```text
DINN(swdi bits)
```

These are straightforward because they do not need ACK-dependent branching.
They should keep the SPI route active for the whole sequence and restore GPIO or
dedicated output only at the end.

## WAIT/FAULT and recovery handling

This is the main reason not every SWD transfer can blindly be one SPI
transaction.

For read transfers:

- If `data_phase` is enabled and ACK is WAIT/FAULT, DAPLink clocks dummy data
  phase cycles. In that configuration `CMD8 + DUMMY1 + DIN36` may be acceptable
  because the extra clocks are expected.
- If `data_phase` is disabled, one-transaction read over-clocks after WAIT/FAULT.
  In that case use the two-transaction read path.

For write transfers:

- Always decode ACK before driving WDATA.
- Use two transactions.

For protocol-error ACK:

- Stop the SPI path after ACK where possible.
- Restore GPIO/SWDIO high and clock recovery cycles with GPIO or a dedicated
  recovery DOUT/DIN shape.

## Proposed implementation ladder

Keep this behind vendor/test modes first.

### Mode A: read-one-transaction

Read:

```text
CMD8 + DUMMY1 + DIN36
```

Write:

```text
CMD8 + DUMMY1 + DIN4, then DOUT33 on ACK OK
```

Purpose:

- Test the highest payoff path for reads.
- Expected to remove the ACK OK -> RX32 launch gap.

### Mode B: read-two-transaction

Read:

```text
CMD8 + DUMMY1 + DIN3, then DIN33 on ACK OK
```

Write:

```text
CMD8 + DUMMY1 + DIN4, then DOUT33 on ACK OK
```

Purpose:

- Safer protocol-compatible baseline.
- Should still reduce GPIO ACK/turnaround work versus `spi-rx32`.

### Mode C: no-dummy fallback

Read:

```text
CMD8 + DIN37, decode bits 1..3 as ACK, bits 4..35 as data, bit 36 as parity
```

Write:

```text
CMD8 + DIN5, decode bits 1..3 as ACK, then DOUT33 on ACK OK
```

Purpose:

- Use if LA proves dummy does not release SWDIO.

## Register shape changes needed

Current shapes already cover most pieces:

- `TX8`
- `TX33`
- `RX32`
- `RX36`
- `REQ_ACK12`
- `REQ_ACK_RX4`
- `REQ_ACK_RX5`

Add or promote explicit shapes:

| Shape | Transaction |
| --- | --- |
| `REQ_DUMMY_ACK_DATA36` | `CMD8 + DUMMY1 + DIN36` |
| `REQ_DUMMY_ACK_DATA37` | `CMD8 + DUMMY1 + DIN37` |
| `REQ_RX_ACK_DATA37` | `CMD8 + DIN37` fallback |
| `REQ_RX_ACK_DATA38` | `CMD8 + DIN38` fallback |
| `REQ_DUMMY_ACK_TA4` | `CMD8 + DUMMY1 + DIN4` for write |

Implementation detail:

- Keep SWCLK routed to GP-SPI for the whole transaction.
- Use peripheral OE on SWDIO for command+dummy+RX shapes.
- Update only:
  - `GPSPI3.user`
  - `GPSPI3.user1.usr_dummy_cyclelen`
  - `GPSPI3.user2.usr_command_bitlen`
  - `GPSPI3.user2.usr_command_value`
  - `GPSPI3.ms_dlen.ms_data_bitlen`
- Do not re-run IDF transaction scheduling in the hot path.

## Expected performance impact

Largest win:

- One-transaction read removes the current gap between ACK and RDATA.
- It also removes separate GPIO ACK sampling and route switch to RX32.

Medium win:

- Two-transaction read/write removes GPIO ACK sampling and the initial
  request-to-turnaround handoff, but still has an ACK-decode-to-data launch gap.

Limited win:

- Line reset and SWJ sequences already map well to SPI TX, but they are not the
  dominant throughput bottleneck for memory read/write.

## Validation plan

1. Implement Mode B first at 100 kHz or 1 MHz:
   - `CMD8 + DUMMY1 + DIN3`
   - `CMD8 + DUMMY1 + DIN4`
   - `DOUT33`
2. Capture SWCLK/SWDIO with LA and verify:
   - P4 releases SWDIO during dummy turnaround.
   - ACK bit positions match dedicated GPIO baseline.
   - Write post-ACK turnaround is one clock.
3. Implement Mode A read:
   - `CMD8 + DUMMY1 + DIN36`
   - Verify IDCODE, CTRL/STAT, AP IDR, TAR/DRW, RDBUFF.
4. Test WAIT/FAULT behavior explicitly:
   - with `data_phase = 0`
   - with `data_phase = 1`
5. Only after waveform and OpenOCD/Keil pass, consider replacing native
   DAPLink transfer internals.

## Decision

- Full SWD read can likely be one GP-SPI multi-phase transaction:
  `CMD8 + DUMMY1 + DIN36`, with `DIN37` optional for final turnaround.
- Full SWD write should be two transactions:
  `CMD8 + DUMMY1 + DIN4` followed by `DOUT33` only after ACK OK.
- Line reset/SWJ/SWD sequence output can be one TX transaction per sequence.
- Native DAPLink behavior should not be changed until vendor modes prove dummy
  high-Z, ACK alignment, WAIT/FAULT behavior, and full AP/DP workloads.
