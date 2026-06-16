# SWD SPI Clock Actual-Frequency Check

Date: 2026-06-16

## Scope

This step only addressed the current `spi-reqack-dummy` IDCODE failure at
requested 32 MHz. The follow-up items about write verification, SWJ sequence,
fallback modes, SPI assist optimization, and flash loaders remain pending and
require manual confirmation before proceeding.

## Code Changes

- `code/hbprobe/main/hbprobe_dap.c`
  - Replaced the previous GP-SPI source pre-divider selection with an explicit
    `hs_div` / `mst_div` / SPI clock-register search.
  - Exposes the selected GP-SPI clock plan in status:
    `source_hs_div`, `source_mst_div`, `source_pre_div`, and `clock_reg`.
- `code/hbprobe/main/hbprobe_dap.h`
  - Added the four clock-plan fields to `hbprobe_swd_spi_status_t`.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Extended `swd-status` decoding from 35 to 39 words.

The old clock selection effectively limited the GP-SPI peripheral clock to
80 MHz. A requested 32 MHz therefore became 80 / 3 = 26.666 MHz. The new code
can select an actual 32 MHz clock.

## H750 Clock Evidence

The H750 external crystal is 25 MHz. Before benchmarking, OpenOCD confirmed the
target firmware initialized the H750 to the intended 480 MHz core clock:

```text
python skill\check_h750_clock_openocd.py --adapter-khz 1000 --reset-run-ms 500
```

Result:

```text
sysclk_source=PLL1
pll1=src=HSE m=5 n=192 p=2 q=15 r=2 vco_in=5MHz vco=960MHz p=480MHz q=64MHz r=480MHz
computed=sysclk=480MHz d1_core=480MHz hclk=240MHz
flash_latency_ws=4 vos=3 vos_ready=True
```

After a separate `reset run`, the target was halted without reset and checked
again:

```text
python skill\check_h750_clock_openocd.py --adapter-khz 1000 --reset-run-ms 0
```

Result was again:

```text
sysclk_source=PLL1
computed=sysclk=480MHz d1_core=480MHz hclk=240MHz
```

Therefore the 32 MHz IDCODE failure is not explained by the H750 remaining on a
slow reset/default clock.

## Benchmark Results

All rows used:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 10000 --mode-clock-khz <freq> --iterations 20 --swd-request 0x02 --keep-mode
```

The host initializes SWD in `dedicated` mode at 10 MHz, then switches only the
experimental transfer path to `spi-reqack-dummy`.

| Requested mode clock | Actual clock | Result | Last ACK | Last data |
|---:|---:|---:|---:|---:|
| 24.000 MHz | 24.000 MHz | 20/20 OK | `0x01` | `0x6ba02477` |
| 26.666 MHz | 26.666 MHz | 20/20 OK | `0x01` | `0x6ba02477` |
| 30.000 MHz | 30.000 MHz | 5/20 OK | `0x07` on failures | `0x00000000` |
| 32.000 MHz | 32.000 MHz | 0/20 OK | `0x07` | `0x00000000` |

For 32 MHz, `swd-status` reported:

```text
requested_hz=32000000
actual_khz=32000
io_mode=10
last_read_count=3
last_read_raw_lo=224
last_read_value_lo=7
source_hs_div=3
source_mst_div=5
source_pre_div=15
clock_reg=0x80000000
```

`last_read_raw_lo=0xe0` maps to logical ACK `0x07`, so the failing point is the
request/turnaround/ACK portion before the 34-bit data phase.

## Conclusion

The earlier "32 MHz works" result was not a true 32 MHz SWCLK result. It was
actually the old divider path producing about 26.666 MHz.

After fixing clock selection, true 32 MHz is generated but the current
`spi-reqack-dummy` path fails during ACK sampling. With the H750 verified at
480 MHz, the current evidence points to the P4 GP-SPI/SWD timing path, most
likely request-to-turnaround timing, ACK sample phase, or the selected GP-SPI
clock plan. It is not a target-core-clock initialization issue.

No LA waveform was captured in this step. The next debugging step should use
CH8/SWDIO and CH9/SWCLK to compare the passing 26.666 MHz case and failing
32 MHz case around the T0 `CMD8 + DUMMY1 + DIN3` transaction.

## State Restored

After the tests, P4 SWD I/O mode was restored to `dedicated`:

```text
io_mode=5
dedicated_enabled=1
swclk_out_sel=222
swdio_out_sel=223
```
