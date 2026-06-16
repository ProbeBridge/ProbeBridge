# 2026-06-16 SWD pure/SPI-heavy mode implementation notes

## Scope

This describes the implementation at commit:

```text
f5aad3b Document SWD ACK to data gap cause
```

That is the version immediately before commit `5b251c4`, which added fine ACK
handoff timing for:

- wait for SPI done
- read FIFO
- decode ACK
- switch GPIO matrix/SPI route
- launch RX32 transaction

No firmware code is changed by this note.

## Terminology

In this version, "pure SPI mode" is not a single GP-SPI transaction for the
entire SWD transfer. The code has several SPI-heavy experimental modes, and they
replace different SWD phases with GP-SPI transactions.

The important distinction is:

- `spi-req`, `spi-rx32`, `spi-byte`, `spi-data32` use normal GPIO for at least
  turnaround/ACK/parity or recovery phases.
- `spi-reqack-*` tries to move request + turnaround + ACK into one GP-SPI
  transaction, but still uses a second transaction for data and GPIO for some
  final recovery/parity/idle steps.
- `dedic-spi-data*` is not pure SPI; it keeps request/ACK/parity on dedicated
  GPIO and only accelerates read data through GP-SPI.

## Exposed modes

`code/hbprobe/main/hbprobe_dap.h` at `f5aad3b` defines:

| Mode | ID | Description |
| --- | ---: | --- |
| `gpio` | 0 | GPIO-only reference. |
| `spi-split` | 1 | Legacy split SPI experiment. |
| `spi-req` | 2 | SPI emits request. Turnaround, ACK, data, parity mostly GPIO. |
| `spi-rx32` | 3 | SPI emits request and receives read-data; ACK/parity GPIO. |
| `spi-byte` | 4 | SPI request plus SPI read/write data experiment. |
| `dedicated` | 5 | Dedicated GPIO fast path. |
| `spi-data32` | 6 | GPIO request/ACK plus SPI 32-bit data. |
| `dedic-spi-data32` | 7 | Dedicated GPIO request/ACK/parity plus SPI 32-bit data. |
| `dedic-spi-data33` | 8 | Dedicated GPIO request/ACK plus SPI 33-bit data+parity. |
| `dedic-spi-data34` | 9 | Dedicated GPIO request/ACK plus SPI 34-bit data+parity/turnaround assist. |
| `spi-reqack-dummy` | 10 | SPI command+dummy-based request/ACK experiment. |
| `spi-reqack-rx` | 11 | SPI command+RX request/ACK experiment. |

The PC tool maps the same names in `code/hbprobe/tools/hbprobe_bulk.py`.

## SPI hardware setup

The code initializes SPI3 with no fixed pins in the ESP-IDF bus config:

- `mosi_io_num = -1`
- `miso_io_num = -1`
- `sclk_io_num = -1`
- `SPI_DMA_DISABLED`

The hot path manually routes GPIO matrix signals only around the active phase.

Relevant code in `hbprobe_dap.c` at `f5aad3b`:

- Lines 508-539: initialize SPI3 bus without binding SWD pads.
- Lines 539-550: connect SWDIO input to SPI3/SPI2 input signal.
- Lines 560-571: TX device config uses SPI mode 3, half-duplex, 3-wire,
  `SPI_DEVICE_TXBIT_LSBFIRST`.
- Lines 580-591: RX device config uses SPI mode 2, half-duplex, 3-wire.
- Lines 601-623: compute/store actual frequency and direct LL clock register.
- Lines 428-475: cache direct register values for TX/RX hot shapes.

Reason for mode split:

- DAPLink `SW_WRITE_BIT()` drives SWDIO before the low-high SWCLK cycle. On the
  H750 target, GP-SPI TX mode 3 was the verified mapping for request/write.
- DAPLink `SW_READ_BIT()` drives SWCLK low, samples SWDIO in the low phase, then
  drives SWCLK high. With idle-high SWCLK, GP-SPI RX maps to mode 2.

## GPIO matrix routing

The implementation switches SWCLK/SWDIO ownership explicitly:

- `hbprobe_dap_connect_swd_spi_tx()` routes `SWCLK -> SPI3_CK_PAD_OUT_IDX` and
  `SWDIO -> SPI3_D_PAD_OUT_IDX`, then enables both outputs.
- `hbprobe_dap_connect_swd_spi_rx()` routes `SWCLK -> SPI3_CK_PAD_OUT_IDX`,
  enables SWCLK output, and disables SWDIO output.
- `hbprobe_dap_connect_swd_spi_req_ack()` routes SWCLK to SPI3 and routes SWDIO
  with peripheral OE for command+ACK SIO experiments.
- `hbprobe_dap_release_swd_turnaround()` and
  `hbprobe_dap_release_swd_input_clock()` restore GPIO ownership and set SWDIO
  high-Z when the target must drive ACK/data.

This means the line is not left permanently under SPI control. It is switched
between GPIO and SPI at legal SWD phase boundaries.

## Register hot path

The hot path does not call `spi_device_polling_transmit()` for every transfer.
It writes GP-SPI registers directly:

- `GPSPI3.user.val`
- `GPSPI3.ctrl.val`
- `GPSPI3.misc.val`
- `GPSPI3.ms_dlen.ms_data_bitlen`
- `GPSPI3.data_buf[n].buf`
- `GPSPI3.cmd.usr`

Core helpers:

- `hbprobe_swd_spi_fast_apply_shape(shape)`: preloads a transaction shape.
- `hbprobe_swd_spi_fast_start_wait()`: sets `GPSPI3.cmd.usr = 1` and polls
  until done.
- `hbprobe_swd_spi_direct_tx_words()`: generic direct TX helper.
- `hbprobe_swd_spi_direct_rx()`: generic direct RX helper.
- `hbprobe_swd_spi_req_ack_start_wait()`: command/RX request+ACK transaction.

Shape examples:

| Shape | Register effect |
| --- | --- |
| `TX8` | `ms_data_bitlen = 7`, sends one SWD request byte. |
| `TX32` | `ms_data_bitlen = 31`, sends WDATA[31:0]. |
| `TX33` | `ms_data_bitlen = 32`, sends WDATA[31:0] + parity. |
| `RX32` | `ms_data_bitlen = 31`, receives RDATA[31:0]. |
| `RX36` | `ms_data_bitlen = 35`, receives ACK[2:0] + RDATA[31:0] + parity. |
| `REQ_ACK12` | command=8-bit request, one dummy turnaround clock, 3-bit ACK RX. |
| `REQ_ACK_RX4` | command=8-bit request, 4 received bits: turnaround + ACK. |
| `REQ_ACK_RX5` | command=8-bit request, 5 received bits: turnaround + ACK + write turnaround. |

At `f5aad3b`:

- `HBPROBE_SWD_SPI_READ_ACK_DATA_COMBINED = 0`
- `HBPROBE_SWD_SPI_DUAL_PERIPH_RX32 = 1`
- `HBPROBE_SWD_SPI_REQ_ACK_MIXED = 0`
- `HBPROBE_SWD_SPI_ACK4_ON_SPI2 = 0`

So RX36 and ACK4-on-SPI2 existed as code paths/compile-time experiments, but the
normal active path was not "one transfer covers ACK+data".

## SWD transfer flow in `spi-rx32`

`SWD_Transfer()` calls `hbprobe_swd_spi_transfer_fast()` for `spi-rx32`.

Read transfer flow:

1. Route to SPI TX.
2. Apply `TX8`.
3. Put encoded SWD request byte into `GPSPI3.data_buf[0]`.
4. Start SPI and wait for request done.
5. Restore GPIO/input-clock state for turnaround.
6. Preload RX32 shape.
7. Generate turnaround clock by GPIO.
8. Read ACK by GPIO.
9. If ACK OK:
   - route to SPI RX or SPI2 RX32 if prepared,
   - start RX32 and wait,
   - read raw `data_buf`,
   - reverse bits per byte to reconstruct SWD LSB-first value,
   - restore GPIO input clock,
   - read parity by GPIO,
   - generate final turnaround by GPIO,
   - restore SWDIO output high.

Write transfer flow:

1. Request is still `TX8`.
2. Turnaround and ACK are GPIO.
3. If ACK OK:
   - generate write turnaround by GPIO,
   - route to SPI TX,
   - start `TX32` for WDATA[31:0],
   - restore GPIO,
   - output parity bit by GPIO.

So `spi-rx32` is SPI-heavy but not fully SPI-only. Its request and 32-bit data
window use SPI; ACK and parity are still GPIO.

## SWD transfer flow in `spi-reqack-*`

`spi-reqack-dummy` and `spi-reqack-rx` enter
`hbprobe_swd_spi_reqack_transfer_fast()`.

Read transfer flow:

1. Select a request/ACK shape:
   - dummy mode uses `REQ_ACK12` for read.
   - RX mode uses `REQ_ACK_RX4` for read.
2. Route SWCLK/SWDIO to SPI request+ACK mode with peripheral OE on SWDIO.
3. Use command bits for the 8-bit SWD request.
4. Receive ACK bits in the same GP-SPI transaction.
5. Decode ACK from raw FIFO:
   - dummy shape: `bits & 0x07`
   - RX4/RX5 shape: `(bits >> 1) & 0x07`
6. If ACK OK, preload/start RX32 for read data.
7. Restore GPIO, read parity by GPIO, final turnaround by GPIO.

Write transfer flow:

1. Use request+ACK shape, with RX5 including write turnaround.
2. If ACK OK, route to SPI TX and send `TX33` where possible.
3. Restore GPIO and finish idle/recovery.

These are the closest implementations to "pure SPI request/ACK", but they were
still diagnostic and did not become the stable path.

## Why it was not fully pure SPI

The implementation stops short of one continuous all-SPI SWD transfer because:

1. SWDIO direction changes are protocol-visible:
   - host drives request,
   - target drives ACK/read data,
   - host may drive write data.
2. ESP32-P4 GP-SPI SIO direction/OE and GPIO matrix routing must be changed at
   those boundaries.
3. ACK/data/parity bit counts are not naturally aligned to a single simple
   byte/word path unless using custom shapes such as RX36/TX33.
4. The stable DAPLink-equivalent read sample point required RX mode 2, while TX
   request/write stayed mode 3.
5. The request+ACK combined modes were not yet stable enough for production.

## Validation state at this version family

Evidence from earlier reports:

- `report/swd_spi_rx_mode2_fix_20260612.md`: `spi-rx32` passed DPIDR and CPU
  examination after RX mode 2 fix at 100 kHz, 1 MHz, 5 MHz, and 10 MHz.
- `report/swd_spi_queue_ram_loader_20260612.md`: `spi-req`, `spi-rx32`, and
  `spi-byte` passed OpenOCD SRAM benchmark sweeps, but did not improve
  throughput.
- Later reports found that stable performance work moved toward
  `dedic-spi-data*`, because small SPI segments did not beat dedicated GPIO once
  route switching and transaction setup were included.

## Practical summary

At `f5aad3b`, "pure SPI mode" means experimental SPI-heavy SWD transfer paths:

- implemented by direct GP-SPI register programming, not normal IDF transaction
  calls in the hot loop,
- selected by vendor command / `hbprobe_bulk.py --mode`,
- routed dynamically through the GPIO matrix,
- using SPI mode 3 for request/write and SPI mode 2 for read,
- still relying on GPIO for some SWD ownership transitions, ACK/parity, or
  recovery cycles depending on the mode.

The code did implement pure/SPI-heavy modes. The unresolved issue was not
absence of implementation, but whether those modes were wire-equivalent and fast
enough across full AP/DP/OpenOCD/Keil workloads.
