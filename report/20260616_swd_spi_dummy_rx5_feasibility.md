# 2026-06-16 SWD SPI Dummy Phase And RX5 Feasibility

## Scope

This note answers whether ESP32-P4 GP-SPI dummy phase can be used as an SWD
turnaround clock with SWDIO released, and whether a request plus RX5 phase can
combine `turnaround + ACK + turnaround` into one SPI transaction.

No firmware behavior was changed in this task.

## Sources Checked

- Project base commit before this report: `cf2ef5e`
- Local ESP-IDF commit: `81c82aab`
- Current hot path:
  - `code/hbprobe/main/hbprobe_dap.c`
  - `code/hbprobe/main/cmsis_dap/SW_DP.c`
- ESP-IDF GP-SPI files:
  - `G:/esp32-s3/esp-idf/components/soc/esp32p4/register/hw_ver3/soc/spi_struct.h`
  - `G:/esp32-s3/esp-idf/components/esp_hal_gpspi/esp32p4/include/hal/spi_ll.h`
  - `G:/esp32-s3/esp-idf/components/esp_driver_spi/src/gpspi/spi_master.c`
- Local TRM excerpts:
  - `skill/trm_spi_page_2197.txt`
  - `skill/trm_spi_page_2223.txt`
  - `skill/trm_spi_page_2225.txt` through `skill/trm_spi_page_2227.txt`

## Register And Driver Findings

Relevant ESP32-P4 GP-SPI register fields:

- `SPI_USER_REG.doutdin`: enable full duplex. SWD SIO must keep this cleared.
- `SPI_USER_REG.sio`: enables 3-line half-duplex; MOSI and MISO share one pin.
- `SPI_USER_REG.usr_dummy_idle`: when set, SPI clock is disabled in dummy phase.
  Therefore SWD turnaround dummy clocks require `usr_dummy_idle = 0`.
- `SPI_CTRL_REG.dummy_out`: `0` means bus signals are not output in dummy phase.
  This is the key register bit for using dummy as a high-Z turnaround phase.
- `SPI_MS_DLEN_REG.ms_data_bitlen`: bit length is `bit_num - 1`.
- P4 LL defines `SPI_LL_TX_MINI_EXTRA_BITS = 1` and
  `SPI_LL_RX_MINI_EXTRA_BITS = 1`.
- The TRM "unaligned byte transfer" rule is still bus-width aligned: transfer
  bit length must be a multiple of 1/2/4/8 in 1/2/4/8-bit mode. For SWD this is
  acceptable because the intended path is 3-line SIO, 1-bit data mode. RX4,
  RX5, TX33, and RX34 are valid in that mode. They must not be tested with DIO,
  QIO, or OPI data modes enabled.

Current project state:

- `hbprobe_swd_spi_prepare_fast_regs()` already configures SIO half-duplex:
  `doutdin = 0`, `sio = 1`.
- The same setup already sets `ctrl.dummy_out = 0`.
- The existing experimental `REQ_ACK12` shape enables one dummy clock and sets
  `usr_dummy_idle = 0`, with `usr_dummy_cyclelen = 0` for one SWD turnaround
  clock.

IDF high-level `spi_master` validation still has constraints around half-duplex
TX+RX phases and dummy phases. For this SWD hot path the direct-register vendor
mode remains the right test vehicle. Do not infer feasibility from only the
high-level transaction API.

## Dummy Phase High-Z Assessment

The register definition strongly suggests this configuration should work:

```text
sio = 1
doutdin = 0
usr_dummy = 1
usr_dummy_idle = 0
dummy_out = 0
```

Expected external behavior:

- SWCLK continues for the dummy turnaround clock.
- SPI does not drive the shared data bus during dummy.
- The target can drive ACK on the following RX clocks.

Remaining uncertainty:

- The register text says bus signals are not output, but it does not explicitly
  prove the GPIO matrix/peripheral-OE path releases SWDIO exactly as required.
- Because SWDIO is routed through GPIO matrix/peripheral OE in this project,
  external LA confirmation on SWDIO is still required before merging into the
  native DAPLink transfer path.

## Request Plus RX5 Feasibility

There are two different cases.

### SWD Read Transfer

Normal read transfer order after request:

```text
request(8) -> turnaround(1) -> ACK(3) -> read data(32) -> parity(1) -> turnaround(1)
```

There is no host-side turnaround between ACK and read data. If `RX5` is used as
`turnaround + ACK + turnaround` before the read data phase, it inserts one extra
clock before data and will misalign the 32-bit read value.

For read transfers, use one of these instead:

```text
CMD8(request) + DUMMY1(turnaround) + DIN3(ACK)
CMD8(request) + DIN4(turnaround + ACK)        // fallback if dummy is not high-Z
```

After ACK OK, launch the data phase as `DIN33` or `DIN34` depending on whether
the final turnaround is included in the same SPI receive.

### SWD Write Transfer

Normal write transfer order after request:

```text
request(8) -> turnaround(1) -> ACK(3) -> turnaround(1) -> write data(32) -> parity(1)
```

For write transfers, combining `turnaround + ACK + turnaround` is protocol
valid. Two candidate shapes are:

```text
CMD8(request) + DUMMY1(turnaround) + DIN4(ACK + turnaround)
CMD8(request) + DIN5(turnaround + ACK + turnaround)  // no-dummy fallback
```

Then, only if ACK is OK, issue a separate `DOUT33` for write data plus parity.
This separate launch is still needed because SWD requires ACK decode before
driving write data.

## Recommended Test Matrix

Add only vendor/test modes first, not native DAPLink behavior:

| Mode | Shape | Purpose |
| --- | --- | --- |
| `spi-req-ack-dummy-read` | `CMD8 + DUMMY1 + DIN3` | Verify dummy high-Z and read ACK alignment |
| `spi-req-ack-rx4-read` | `CMD8 + DIN4` | Fallback if dummy does not release SWDIO |
| `spi-req-ack-dummy-write` | `CMD8 + DUMMY1 + DIN4` | Verify write ACK plus post-ACK turnaround |
| `spi-req-ack-rx5-write` | `CMD8 + DIN5` | No-dummy write fallback |

Capture requirements:

- Start at 100 kHz or 1 MHz so SWDIO phase ownership is visually auditable.
- Capture SWCLK, SWDIO, and marker GPIO32/GPIO33.
- Verify that SWDIO is not driven by P4 during turnaround clocks.
- Verify ACK bit positions against the current dedicated-IO baseline.
- Only after low-speed phase ownership is correct, retest at 10/20/32/40 MHz.

## Decision

- Dummy phase should be tried first because current P4 registers provide the
  correct control bits: `dummy_out = 0` and `usr_dummy_idle = 0`.
- If LA shows dummy does not release SWDIO through the GPIO matrix/OE path, use
  the no-dummy fallback:
  - read: `CMD8 + DIN4`, ignore bit 0 as turnaround, decode bits 1..3 as ACK.
  - write: `CMD8 + DIN5`, ignore bit 0 and bit 4 as turnarounds, decode bits
    1..3 as ACK.
- Do not use RX5 for read ACK. It is valid for write ACK plus the second
  turnaround, but it would add an illegal extra clock before read data.

## Next Implementation Step

Implement the four shapes above behind vendor/test commands, with the direct
GP-SPI register path. Keep native CMSIS-DAP transfer behavior untouched until
low-speed LA captures prove phase ownership and ACK alignment.
