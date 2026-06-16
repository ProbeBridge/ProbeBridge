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

## ACK decision rule

Correction after review:

ACK must be decoded by the CPU before any data phase is launched. Do not use a
production SWD path that assumes ACK OK.

This invalidates the earlier idea of using a normal production read transfer as
one blind transaction:

```text
CMD8(request) + DUMMY1(turnaround) + DIN36(ACK3 + RDATA32 + parity)
```

That shape may remain useful as a diagnostic stress test, but it is not a
DAPLink-compatible production mapping because it clocks read-data bits before
the host has judged whether ACK is OK, WAIT, FAULT, or protocol error.

## Best read-transfer mapping

### Production-compatible read mapping

```text
T0: CMD8(request) + DUMMY1(turnaround) + DIN3(ACK)
CPU: decode ACK
T1 on ACK OK: DIN33(RDATA32 + parity)
```

Optional variant:

```text
T1 on ACK OK: DIN34(RDATA32 + parity + final turnaround)
```

Pros:

- ACK is always judged by CPU before data.
- WAIT/FAULT/protocol-error recovery can follow DAPLink semantics.
- `DIN34` can still remove the data-parity to final-turnaround GPIO handoff once
  ACK OK is known.

Cons and risks:

- There is necessarily an ACK decode + second SPI launch gap before RDATA.
- Dummy high-Z must be proven by LA. Register configuration says it should work,
  but the GPIO matrix/peripheral-OE behavior must be observed externally.
- `USER2.usr_command_value` changes for every request, so the command register
  still needs a per-transfer update.

No-dummy fallback if dummy does not release SWDIO:

```text
T0: CMD8(request) + DIN4(turnaround + ACK3), ignore bit 0
CPU: decode ACK from bits 1..3
T1 on ACK OK: DIN33 or DIN34
```

### Diagnostic read-only stress shape

```text
CMD8(request) + DUMMY1(turnaround) + DIN36(ACK3 + RDATA32 + parity)
```

Use this only to measure the theoretical best-case ACK-to-data continuity on a
known-OK target operation such as repeated IDCODE. It must not be merged into
normal DAPLink transfer handling.

## Best write-transfer mapping

### Minimum transaction count

```text
T0: CMD8(request) + DUMMY1(turnaround) + DIN3(ACK)
CPU: decode ACK
T1 on ACK OK: DUMMY1(write-turnaround) + DOUT33(WDATA32 + parity)
```

No-dummy fallback:

```text
T0: CMD8(request) + DIN4(turnaround + ACK3), ignore bit 0
CPU: decode ACK from bits 1..3
T1 on ACK OK: one GPIO turnaround clock, then DOUT33(WDATA32 + parity)
```

This is the best practical mapping. A single blind write transaction is not
acceptable because SWD requires ACK to be checked before the probe drives WDATA.
If the target returns WAIT/FAULT, driving WDATA would violate the protocol and
can create line contention or state misalignment.

`CMD8 + DUMMY1 + DIN4` or `CMD8 + DIN5` can still be tested as an optimization
because the extra post-ACK bit is only turnaround, not WDATA. However the safer
first implementation should stop T0 at ACK and let the CPU explicitly choose the
next phase.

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

- Always decode ACK after T0.
- If ACK OK, launch `DIN33`/`DIN34`.
- If ACK WAIT/FAULT and `data_phase` is enabled, launch a selected dummy data
  phase as a separate CPU-decided transaction.
- If ACK WAIT/FAULT and `data_phase` is disabled, do not clock read data.

For write transfers:

- Always decode ACK before driving WDATA.
- Use two transactions.
- If ACK WAIT/FAULT and `data_phase` requires dummy write clocks, drive those as
  a separate CPU-decided transaction, not as blind WDATA.

For protocol-error ACK:

- Stop the SPI path after ACK where possible.
- Restore GPIO/SWDIO high and clock recovery cycles with GPIO or a dedicated
  recovery DOUT/DIN shape.

## Proposed implementation ladder

Keep this behind vendor/test modes first.

### Mode A: ACK-first production mapping

Read:

```text
T0: CMD8 + DUMMY1 + DIN3
T1: DIN33 or DIN34 only after ACK OK
```

Write:

```text
T0: CMD8 + DUMMY1 + DIN3
T1: DUMMY1 + DOUT33 only after ACK OK
```

Purpose:

- Production-compatible ACK handling.
- Minimizes GPIO bitbang while preserving CPU ACK judgment.

### Mode B: post-ACK-turnaround-in-T0 optimization

Write-only candidate after Mode A passes:

```text
T0: CMD8 + DUMMY1 + DIN4
CPU: decode ACK from first 3 DIN bits, fourth bit is write turnaround
T1: DOUT33 only after ACK OK
```

Purpose:

- Reduces one extra turnaround transaction/write GPIO cycle.
- Still does not drive WDATA before ACK judgment.

### Mode C: no-dummy fallback

Read/write ACK phase:

```text
T0: CMD8 + DIN4, ignore bit 0, decode bits 1..3 as ACK
```

Purpose:

- Use if LA proves dummy does not release SWDIO.

### Mode D: diagnostic read-overclock

```text
CMD8 + DUMMY1 + DIN36
```

Purpose:

- Measure theoretical continuous ACK-to-RDATA timing on a known-OK operation.
- Not production-compatible because ACK is judged after data clocks.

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
| `REQ_DUMMY_ACK3` | `CMD8 + DUMMY1 + DIN3` |
| `REQ_RX_ACK4` | `CMD8 + DIN4` fallback |
| `REQ_DUMMY_ACK_TA4` | `CMD8 + DUMMY1 + DIN4` for write |
| `TA_TX33` | `DUMMY1 + DOUT33` for ACK-OK write data |
| `DIAG_REQ_DUMMY_ACK_DATA36` | diagnostic-only `CMD8 + DUMMY1 + DIN36` |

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

Largest production-compatible win:

- Request + turnaround + ACK moves into one SPI transaction.
- GPIO ACK sampling is removed.
- Write data can use `DUMMY1 + DOUT33` after ACK OK.

Remaining unavoidable cost:

- CPU ACK decode and branch before read data or write data.
- Second SPI launch before RDATA/WDATA.

Limited win:

- Line reset and SWJ sequences already map well to SPI TX, but they are not the
  dominant throughput bottleneck for memory read/write.

## Validation plan

1. Implement Mode A first at 100 kHz or 1 MHz:
   - `CMD8 + DUMMY1 + DIN3`
   - `DIN33`/`DIN34` after ACK OK
   - `DUMMY1 + DOUT33` after ACK OK
2. Capture SWCLK/SWDIO with LA and verify:
   - P4 releases SWDIO during dummy turnaround.
   - ACK bit positions match dedicated GPIO baseline.
   - No data clocks are emitted before CPU ACK judgment.
3. Verify IDCODE, CTRL/STAT, AP IDR, TAR/DRW, RDBUFF.
4. Test WAIT/FAULT behavior explicitly:
   - with `data_phase = 0`
   - with `data_phase = 1`
5. Optional diagnostic only: test `CMD8 + DUMMY1 + DIN36` to measure theoretical
   best-case continuity, but do not use it as normal DAPLink behavior.
6. Only after waveform and OpenOCD/Keil pass, consider replacing native
   DAPLink transfer internals.

## Decision

- Production SWD read should be at least two CPU-visible phases:
  `CMD8 + DUMMY1 + DIN3`, CPU ACK decode, then `DIN33`/`DIN34` only on ACK OK.
- Production SWD write should be at least two CPU-visible phases:
  `CMD8 + DUMMY1 + DIN3`, CPU ACK decode, then `DUMMY1 + DOUT33` only on ACK OK.
- Line reset/SWJ/SWD sequence output can be one TX transaction per sequence.
- Native DAPLink behavior should not be changed until vendor modes prove dummy
  high-Z, ACK alignment, WAIT/FAULT behavior, and full AP/DP workloads.
