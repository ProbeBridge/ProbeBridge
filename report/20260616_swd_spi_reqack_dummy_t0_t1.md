# 2026-06-16 SWD SPI reqack-dummy T0/T1 implementation

## Scope

Implemented the experimental vendor SWD mode `spi-reqack-dummy` as a two
transaction SWD transfer path:

- Read:
  - T0: `CMD8(request) + DUMMY1 + DIN3(ACK)`
  - CPU decodes ACK.
  - T1 on ACK OK: `DIN34`, with data window fix.
- Write:
  - T0: `CMD8(request) + DUMMY1 + DIN3(ACK)`
  - CPU decodes ACK.
  - T1 on ACK OK: `DUMMY1 + DOUT33(WDATA32 + parity)`.

The native DAPLink/default path remains unchanged. This code is still selected
only through the vendor/test SWD I/O mode.

## Code Changes

- `code/hbprobe/main/hbprobe_dap.c`
  - Added GP-SPI fast shapes:
    - `RX33`
    - `RX34`
    - `DUMMY_TX33`
  - Reworked `hbprobe_swd_spi_reqack_transfer_fast()`:
    - uses one T0 request/ACK transaction for both read and write.
    - reads data through RX34 after ACK OK in `spi-reqack-dummy`.
    - writes data through `DUMMY1 + DOUT33` after ACK OK.
  - Restored combined req+ack shapes to use the RX base user register.
  - Fixed ACK decode for `REQ_ACK12`: the 3-bit field is reversed in the FIFO
    relative to the logical CMSIS-DAP ACK value.
  - Fixed RX34 data unpack: observed FIFO data was shifted by one bit, so
    logical RDATA is `(bits << 1) | bit32`, and parity is `bit33`.

- `code/hbprobe/tools/hbprobe_bulk.py`
  - `swd-bench-transfer-generic --mode spi-reqack-dummy` and
    `--mode spi-reqack-rx` now initialize SWD using `dedicated`, then switch to
    the requested experimental mode before the benchmark transfer.
  - This keeps the single USB test command usable while SWJ sequence handling in
    reqack mode remains under investigation.

## Verification

Build and flash:

```text
idf.py -C code\hbprobe -p COM23 build flash
```

Result: build passed and flash verified on COM23.

Dedicated baseline:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode dedicated --clock-khz 1000 --iterations 3 --swd-request 0x02
```

Result: `3/3` ACK OK, IDCODE `0x6ba02477`.

Reqack-dummy read, simplified command after helper fix:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 20000 --iterations 20 --swd-request 0x02
```

Result: `20/20` ACK OK, IDCODE `0x6ba02477`, average `5678.9` cycles /
`15.775 us`.

32 MHz smoke:

```text
python code\hbprobe\tools\hbprobe_bulk.py swd-bench-transfer-generic --mode spi-reqack-dummy --clock-khz 32000 --iterations 20 --swd-request 0x02
```

Result: `20/20` ACK OK, IDCODE `0x6ba02477`, average `5511.8` cycles /
`15.311 us`.

Frequency sweep summary for DP IDCODE read:

| Requested SWD clock | Result |
|---:|---|
| 1 MHz | 20/20 OK |
| 5 MHz | 20/20 OK |
| 10 MHz | 20/20 OK |
| 20 MHz | 20/20 OK |
| 24 MHz | 20/20 OK |
| 30 MHz | failed, mostly protocol |
| 32 MHz | 20/20 OK |
| 40 MHz | failed, mostly protocol |

The non-monotonic 30 MHz/32 MHz result suggests an SPI divider/phase sampling
effect rather than a simple target speed limit.

## Waveform Evidence

All captures include CH8/SWDIO and CH9/SWCLK and were also converted to DSView
`.dsl`.

- Pre-fix reqack-dummy T0:
  - `skill/captures/swd_reqack_dummy_t0_direct_20260616_145548.sr`
  - `skill/captures/swd_reqack_dummy_t0_direct_20260616_145548.dsl`
- Dedicated baseline:
  - `skill/captures/swd_dedicated_idcode_t0_direct_20260616_145801.sr`
  - `skill/captures/swd_dedicated_idcode_t0_direct_20260616_145801.dsl`
- Fixed 20 MHz reqack-dummy read:
  - `skill/captures/swd_reqack_dummy_20m_fixed_20260616_150418.sr`
  - `skill/captures/swd_reqack_dummy_20m_fixed_20260616_150418.dsl`

Findings from edge extraction:

- GP-SPI command phase sends the correct SWD request `0xa5`.
- Physical ACK OK appears as `1,0,0` in the same position as the dedicated
  baseline.
- GP-SPI FIFO representation required a 3-bit reverse for T0 ACK decode.
- RX34 data FIFO was shifted by one bit; the corrected mapping returns
  `0x6ba02477`.

## Open Items

- `spi-reqack-dummy` read T0/T1 is verified up to 32 MHz for repeated DP IDCODE.
- Write T1 code is implemented, but not functionally verified yet. The current
  raw vendor write benchmark returns protocol errors even in dedicated mode, so
  it is not a valid write-path verdict.
- SWJ initialization while already in reqack mode still fails; the host helper
  currently initializes with dedicated and then switches to reqack mode.
- `spi-reqack-rx` no-dummy fallback is not revalidated after this change.
- Next useful work:
  - add a valid vendor write test sequence.
  - capture write T1 `DUMMY1 + DOUT33`.
  - fix SWJ sequence handling for reqack modes or deliberately route all SWJ
    sequence output through the known-good dedicated/TX path.
  - sweep SPI phase/divider settings around 24/30/32/40 MHz with LA evidence.
