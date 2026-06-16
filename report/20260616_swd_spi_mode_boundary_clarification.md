# 2026-06-16 SWD SPI mode boundary clarification

## Scope

This note clarifies the version boundary for the user request:

> Measure after ACK: CPU wait for SPI done, read FIFO, decode ACK, switch GPIO
> matrix/SPI route, then launch RX32 transaction.

No firmware code was changed in this clarification.

## Version boundary

The commit that implemented the ACK handoff timing measurement is:

```text
5b251c4 Measure SWD SPI ACK handoff timing
```

The version immediately before that measurement work is:

```text
f5aad3b Document SWD ACK to data gap cause
```

`5b251c4` changed:

```text
code/hbprobe/main/hbprobe_dap.c                    |  97 +++++--
report/20260616_swd_spi_assist_ack_timing.md       | 144 ++++++++++
skill/analyze_swd_reqack_gap.py                    | 291 +++++++++++++++++++++
skill/captures/swd_reqack_*                         | waveform evidence
skill/captures/swd_spi_rx32_*                       | waveform evidence
```

So `f5aad3b` is the correct commit to inspect if the question is "what was the
state before ACK done/FIFO/decode/route/RX32-launch timing instrumentation?"

## Correction to previous wording

The earlier wording "historical passing SPI assist mode was not pure `spi-rx32`"
was too broad and misleading.

The correct distinction is:

- Pure/SPI-heavy experimental modes were implemented.
- Some of those modes could pass DPIDR/limited OpenOCD tests at earlier points.
- The path that later became the stable performance baseline was the mixed
  dedicated+SPI data path, especially `dedic-spi-data34`.
- The newer `spi-reqack-*` modes that move request+turnaround+ACK into a SPI
  transaction are still failing and remain diagnostic only.

This was not a missing implementation; it was an over-simplified report
interpretation.

## Implemented SWD I/O modes in current source

Defined in `code/hbprobe/main/hbprobe_dap.h` and exposed by
`code/hbprobe/tools/hbprobe_bulk.py`:

| Mode name | ID | Current meaning |
| --- | ---: | --- |
| `gpio` | 0 | GPIO-only reference path. |
| `spi-split` | 1 | Legacy SPI split path. |
| `spi-req` | 2 | SPI request output; ACK/data/parity mostly GPIO. |
| `spi-rx32` | 3 | SPI request output plus SPI read-data phase; ACK/parity GPIO. |
| `spi-byte` | 4 | SPI request/read/write data byte-oriented experiment. |
| `dedicated` | 5 | Dedicated GPIO fast SWD path. |
| `spi-data32` | 6 | GPIO request/ACK plus SPI data32, non-dedicated GPIO. |
| `dedic-spi-data32` | 7 | Dedicated request/ACK/parity plus SPI 32-bit data. |
| `dedic-spi-data33` | 8 | Dedicated request/ACK plus SPI 33-bit data+parity. |
| `dedic-spi-data34` | 9 | Dedicated request/ACK plus SPI 34-bit data+parity/turnaround assist. |
| `spi-reqack-dummy` | 10 | Request+ACK diagnostic SPI transaction with dummy phase. |
| `spi-reqack-rx` | 11 | Request+ACK diagnostic SPI RX transaction. |

## Historical evidence that SPI-heavy modes existed

Relevant earlier commits:

| Commit | Evidence |
| --- | --- |
| `7324b08` | Added SWD SPI I/O modes and waveform analysis. |
| `b9c01f1` | Fixed SPI RX sample point to mode 2. |
| `21aa365` | Added waveform evidence for `spi-rx32` mode 2. |
| `69a2015` | Added SWD SPI mode queue and RAM loader benchmarks. |
| `fe8ca16` | Added `spi-reqack-*` vendor modes. |
| `5b251c4` | Added ACK handoff timing measurement. |

`report/swd_spi_rx_mode2_fix_20260612.md` records that `spi-rx32` passed DPIDR
and CPU examination at 100 kHz, 1 MHz, 5 MHz, and 10 MHz at that time.

`report/swd_spi_queue_ram_loader_20260612.md` records OpenOCD SRAM benchmark
passes for `spi-req`, `spi-rx32`, and `spi-byte`, although they did not improve
end-to-end throughput.

## Current quick check on HEAD

These were run on current HEAD after identifying the version boundary.

Passing IDCODE vendor benchmarks:

```text
spi-req   1 MHz:  10/10 OK, last_data=0x6ba02477
spi-req  10 MHz:  10/10 OK, last_data=0x6ba02477
spi-rx32  1 MHz:  10/10 OK, last_data=0x6ba02477
spi-rx32 10 MHz:  10/10 OK, last_data=0x6ba02477
spi-data32 1 MHz: 10/10 OK, last_data=0x6ba02477
spi-data32 10 MHz: 10/10 OK, last_data=0x6ba02477
```

Failing or not usable in this quick check:

```text
spi-byte  1 MHz:  0/10 OK, last_ack=0x00
spi-split 1 MHz:  0/10 OK, last_ack=0x07
spi-reqack-rx    1 MHz: 0/10 OK, last_ack=0x07
spi-reqack-dummy 1 MHz: 0/10 OK, last_ack=0x07
```

One attempted parallel USB test produced a Windows/libusb access-denied error
because two benchmark processes tried to claim the same WinUSB interface. That
specific run was discarded and repeated serially.

## Practical conclusion

The correct answer is:

1. Pure/SPI-heavy modes were implemented. Saying otherwise was wrong.
2. `f5aad3b` is the commit just before the ACK handoff timing instrumentation.
3. `spi-rx32` and `spi-req` can currently pass limited IDCODE vendor benchmarks.
4. The fully SPI request+ACK variants (`spi-reqack-*`) are implemented but still
   fail and should remain diagnostic.
5. The production/default path should still stay dedicated GPIO until a
   SPI-heavy mode passes full AP/DP/OpenOCD/Keil workloads with waveform
   evidence, not only IDCODE reads.
