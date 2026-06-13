# SWD Dedicated IO and SPI Assist Strategy - 2026-06-13

## Scope

This note summarizes the current SWD/JTAG acceleration direction for HB probe node on ESP32-P4 after re-reading the ESP32-P4 TRM and ESP-IDF dedicated GPIO documentation.

The earlier concern that 33-bit GP-SPI RX was inherently unsafe is no longer treated as a proven hardware limitation. It was a conservative engineering note based on an earlier interpretation and on RX36 experiments that did not follow the SWD state machine for WAIT/FAULT cases. The current decision is based on phase-switch overhead and protocol fit.

## TRM and Driver Facts

- ESP32-P4 HP CPU can run up to 400 MHz.
- Dedicated IO provides 8 CPU GPIO channels through CPU CSRs:
  - `cpu_gpio_oen` at CSR `0x803`
  - `cpu_gpio_in` at CSR `0x804`
  - `cpu_gpio_out` at CSR `0x805`
- TRM describes dedicated IO as bypassing normal APB GPIO access:
  - output driving has no extra latency
  - input sensing has two CPU cycle latency
- Dedicated IO channels are not fixed package pins. `cpu_gpio_in[7:0]`, `cpu_gpio_out[7:0]`, and `cpu_gpio_out_oen[7:0]` are routed through GPIO matrix to physical GPIO pins.
- ESP-IDF dedicated GPIO documentation recommends assembly/CPU LL access for high-speed bit-banging. The fastest set/clear instructions are `csrrsi` and `csrrci`, limited to the lowest four dedicated GPIO channels.
- GP-SPI master data length is bit-based:
  - `SPI_MS_DATA_BITLEN = expected_bit_num - 1`
  - data phase length is `SPI_MS_DATA_BITLEN + 1`
  - unaligned byte transfer requires byte-sized FIFO/buffer storage for the final partial byte, but this does not imply that SCK is forced to an 8-bit multiple.

## Dedicated IO Pin/Channel Policy

Physical pins can remain flexible, but channel order matters. Put the hottest debug signals on the lowest dedicated channels so the fast set/clear instructions can be used.

Recommended dedicated channel assignment:

| Dedicated channel | Signal | Reason |
| --- | --- | --- |
| 0 | `SWCLK / TCK` | hottest clock signal |
| 1 | `SWDIO / TMS` | hot bidirectional data/control signal |
| 2 | `TDI` or `SWDIO_DIR` | JTAG/SWD output or level-shifter direction |
| 3 | `nRESET` or `SWDIO_DIR` | fast control, still within fastest channel group |

If the current prototype pins are retained, map them by bundle order instead of changing the physical pins:

```text
gpio_array[0] = GPIO7   -> dedicated channel 0 -> SWCLK
gpio_array[1] = GPIO8   -> dedicated channel 1 -> SWDIO
gpio_array[2] = GPIO6   -> dedicated channel 2 -> nRESET
gpio_array[3] = DIR     -> dedicated channel 3 -> SWDIO_DIR, if used
```

## Dedicated IO SWD Speed Estimate

Dedicated IO can theoretically toggle a clock very fast, but SWD is not just a clock toggle. A complete SWD bit operation may include SWDIO output, SWCLK edge generation, SWDIO input sampling, shifting, parity, branch, and turnaround/OE control.

Estimated practical ranges:

| Path | Expected range | Notes |
| --- | ---: | --- |
| SWCLK empty toggle | up to about 200 MHz theoretical | two instructions per full period at 400 MHz; not a usable SWD claim |
| SWD write data, unrolled | 50-100 MHz experimental | physical layer and target timing likely dominate |
| SWD read data, unrolled | 50-80 MHz experimental | two CPU cycle input latency is the main limit |
| Full SWD transfer, robust product path | 20-40 MHz target | includes request, ACK, data, parity, turnaround, WAIT/FAULT handling |
| Aggressive full SWD experiment | about 50 MHz | requires short wiring, good level shifting, and waveform proof |

Product-facing SWD target should be conservative:

```text
baseline target: 10-20 MHz stable
optimization target: 20-40 MHz stable
experimental target: 50 MHz
do not advertise: 100/200 MHz SWD
```

## SPI Assist SWD Fit

GP-SPI can shift bit-accurate phases, but SWD has many short protocol phases. SPI assist must pay for:

- SPI transaction start and completion wait
- optional `SPI_UPDATE` if `SPI_USER`, `SPI_MS_DATA_BITLEN`, command/dummy, or shape changes
- data buffer write/read
- SWDIO OE/direction switching
- bit order pack/unpack
- ACK branch handling
- WAIT/FAULT/NOACK early exit

The clean SWD assist split would be:

```text
read:
  TX8 request
  Dedicated IO RX4 turnaround + ACK
  if ACK == OK:
      GP-SPI RX33 data + parity
      Dedicated IO final turnaround/idle
  else:
      Dedicated IO recovery/idle

write:
  TX8 request
  Dedicated IO RX4 turnaround + ACK
  if ACK == OK:
      Dedicated IO turnaround, host takes SWDIO
      GP-SPI TX33 data + parity
      Dedicated IO idle
  else:
      Dedicated IO recovery/idle
```

However, if Dedicated IO can already run full SWD at 30-40 MHz, GP-SPI assist has little or no net value for SWD because the fixed transaction costs eat much of the faster data-phase clock.

## 80 MHz SPI Assist Equivalent SWD Speed

For one successful SWD transfer, approximate the bit budget as:

```text
request              8 bit   Dedicated IO
turnaround + ACK     4 bit   Dedicated IO
data + parity       33 bit   GP-SPI
final turnaround     1 bit   Dedicated IO
total               46 bit
```

Ideal model:

```text
T = 13 / Fd + 33 / 80MHz
Feq = 46 / T
```

Ignoring fixed SPI overhead:

| Dedicated IO short-phase speed | Ideal equivalent SWD speed |
| ---: | ---: |
| 20 MHz | 43.3 MHz |
| 30 MHz | 54.3 MHz |
| 40 MHz | 62.4 MHz |
| 50 MHz | 68.4 MHz |
| 80 MHz | 80.0 MHz |

With `Fd = 40 MHz`, fixed SPI overhead changes the result sharply:

| Added fixed overhead per transfer | Equivalent speed |
| ---: | ---: |
| 0 us | 62.4 MHz |
| 0.2 us | 49.1 MHz |
| 0.3 us | 44.4 MHz |
| 0.5 us | 37.2 MHz |
| 0.8 us | 29.9 MHz |

Decision:

- If pure Dedicated IO full SWD is below 20 MHz, 80 MHz SPI assist may be useful.
- If pure Dedicated IO full SWD reaches 30 MHz, SPI assist gives only moderate benefit.
- If pure Dedicated IO full SWD reaches 40 MHz, SPI assist is unlikely to justify the added complexity unless fixed overhead is proven below about 0.2 us.

## JTAG GP-SPI Assist Fit

JTAG is a much better fit for GP-SPI assist than SWD.

During long `Shift-DR` and `Shift-IR` phases:

```text
TCK  <- SPI SCK
TDI  <- SPI MOSI
TDO  -> SPI MISO
TMS  <- Dedicated IO / GPIO
```

Most bits are shifted with `TMS = 0`, and only the final bit exits the shift state with `TMS = 1`.

Recommended implementation:

```text
short TAP state movement:
  Dedicated IO bitbang

long Shift-DR / Shift-IR:
  GP-SPI full-duplex shift N-1 bits with TMS=0
  Dedicated IO shift final bit with TMS=1
```

Compared with pure Dedicated IO JTAG:

| Pure bitbang | GP-SPI shift | Long-scan line-rate gain |
| ---: | ---: | ---: |
| 20 MHz | 80 MHz | up to 4x |
| 40 MHz | 80 MHz | up to 2x |

The longer the DR/IR scan, the more the SPI transaction overhead is amortized. This makes GP-SPI assist worth keeping for JTAG long shifts even if it is not the SWD main path.

## Current Architecture Decision

Recommended priority:

```text
P0: Dedicated IO full bitbang SWD as the main SWD path
P1: GP-SPI assist for JTAG long DR/IR shifts
P2: GP-SPI assist SWD as optional experiment only
```

Rationale:

- Dedicated IO keeps one SWD state machine and one pin ownership model.
- Dedicated IO handles WAIT/FAULT/NOACK immediately and naturally.
- SWD short phases are too frequent for GP-SPI transaction overhead to disappear.
- GP-SPI is still valuable where the transfer is long and regular, especially JTAG scan chains.

## Required Benchmarks

Add a dedicated benchmark pass before changing the product architecture:

1. Dedicated IO SWCLK empty toggle frequency.
2. Dedicated IO unrolled 32-bit write phase frequency.
3. Dedicated IO unrolled 32-bit read phase frequency.
4. Dedicated IO full IDCODE/DPIDR read at requested `10/20/30/40/50 MHz`.
5. OpenOCD 64 KB SRAM read/write throughput with pure Dedicated IO SWD.
6. GP-SPI start/wait fixed overhead with preconfigured shape.
7. GP-SPI `TX8 -> RX33/TX33` shape-switch overhead with and without `SPI_UPDATE`.
8. SPI done to Dedicated IO turnaround pulse latency.
9. JTAG long `Shift-DR`/`Shift-IR` GP-SPI throughput using `N-1` SPI bits plus one Dedicated IO final bit.

Acceptance rule:

```text
If pure Dedicated IO SWD is stable at 30-40 MHz, do not make GP-SPI assist SWD the default path.
If pure Dedicated IO SWD is below 20 MHz, re-open 80 MHz GP-SPI data-phase assist.
Keep GP-SPI assist for JTAG long shifts regardless.
```
