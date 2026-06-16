# 2026-06-16 SWD SPI Request/ACK Vendor Modes

## Scope

Implemented vendor/test-only SWD I/O modes for the request + turnaround + ACK
SPI-assist plan. Native default DAPLink behavior remains unchanged.

## Firmware Changes

Added two SWD I/O modes:

- `HBPROBE_SWD_IO_SPI_REQACK_DUMMY = 10`
- `HBPROBE_SWD_IO_SPI_REQACK_RX = 11`

These modes are selected through the existing vendor SWD I/O mode command
(`Vendor1`) and can be used by the existing SWD benchmark paths.

Implemented GP-SPI SIO shapes:

| Shape | SPI phases | Use |
| --- | --- | --- |
| `REQ_ACK12` | `CMD8 + DUMMY1 + DIN3` | read request + ACK, dummy turnaround |
| `REQ_ACK_DUMMY4` | `CMD8 + DUMMY1 + DIN4` | write request + ACK + post-ACK turnaround |
| `REQ_ACK_RX4` | `CMD8 + DIN4` | read request + turnaround + ACK, no dummy |
| `REQ_ACK_RX5` | `CMD8 + DIN5` | write request + turnaround + ACK + post-ACK turnaround, no dummy |
| `TX33` | `DOUT33` | write data + parity |

Implementation details:

- SWD mode must be the normal one-turnaround configuration. If turnaround is
  not `1`, the new path returns false before driving the bus so the existing
  slow path can handle it.
- Read transfers use the new request/ACK SPI transaction, then the existing
  RX32 + GPIO parity path.
- Write transfers use the new request/ACK SPI transaction, decode ACK, then
  use `TX33` to send data + parity only if ACK is OK.
- `spi-reqack-dummy` tests whether `dummy_out = 0` truly releases SWDIO through
  the GPIO matrix/peripheral-OE route.
- `spi-reqack-rx` avoids dummy entirely and treats the turnaround clock(s) as
  ignored DIN bits.

## Tool Changes

Updated SWD I/O mode dictionaries in:

- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/benchmark_swd_spi_openocd.py`
- `skill/swd_openocd_stimulus.py`
- `skill/benchmark_h750_flash_openocd.py`
- `skill/autotune_swd_gpio_delay.py`

New command-line mode names:

- `spi-reqack-dummy`
- `spi-reqack-rx`

## Verification

Build:

```text
& G:/esp32-s3/esp-idf/export.ps1; idf.py build
```

Result:

```text
Project build complete.
Generated build/hbprobe.bin
hbprobe.bin binary size 0x93720 bytes.
Smallest app partition is 0x100000 bytes. 0x6c8e0 bytes (42%) free.
```

Python syntax check:

```text
python -m py_compile code/hbprobe/tools/hbprobe_bulk.py skill/benchmark_swd_spi_openocd.py skill/swd_openocd_stimulus.py skill/benchmark_h750_flash_openocd.py skill/autotune_swd_gpio_delay.py
```

Result: passed.

## Not Yet Verified

- Firmware was not flashed in this step.
- No LA waveform was captured in this step.
- `spi-reqack-dummy` still requires external SWDIO waveform proof that dummy
  clocks release the line.
- `spi-reqack-rx` still requires low-speed decode proof that ACK bits are
  aligned as `DIN[1..3]`.

## Next Test

1. Flash this firmware.
2. Set `spi-reqack-dummy` at 100 kHz or 1 MHz.
3. Capture SWCLK, SWDIO, GPIO32, and GPIO33.
4. Verify request, turnaround, ACK, and data alignment.
5. Repeat with `spi-reqack-rx`.
6. Only after low-speed waveform validation, raise clock to 10/20/32/40 MHz.
