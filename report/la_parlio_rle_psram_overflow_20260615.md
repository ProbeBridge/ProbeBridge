# LA PARLIO RLE PSRAM Overflow Benchmark - 2026-06-15

Base commit: `549f508 Retest SWD SPI assist high clocks`

## Goal

Add a standalone benchmark for:

```text
PARLIO RX -> BitScrambler -> internal DMA raw blocks -> 9..16ch word RLE -> PSRAM ring
```

This benchmark does not modify the existing PSRAM benchmark and does not send
compressed data to the LA USB IN endpoints.

## Files Changed

- `code/hbprobe/CMakeLists.txt`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

New CMSIS-DAP vendor requests:

- `HBPROBE_REQ_LA_PRLE_BENCH_CONFIG`
- `HBPROBE_REQ_LA_PRLE_BENCH_START`
- `HBPROBE_REQ_LA_PRLE_BENCH_STOP`
- `HBPROBE_REQ_LA_PRLE_BENCH_STATUS`

New host command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --sample-rate-hz 40000000 \
  --seconds 0.05 \
  --active-channels 16 \
  --psram-buffer-bytes 4194304 \
  --quiet
```

The benchmark uses the already-working PARLIO no-gap mode:

- `on_partial_receive`
- `partial_rx_en=true`
- `indirect_mount=true`

The ISR copies PARLIO partial data into an internal DMA raw block pool. A
separate encode task runs the existing production word-RLE encoder and writes
the compressed frame into PSRAM. No LA USB EP IN transfer is submitted.

## PSRAM Segment Layout

The PSRAM allocation remains a single contiguous allocation, but it is written
as a logical segment ring. A compressed frame never crosses a segment boundary.
If the remaining bytes in the current segment are insufficient, the writer pads
to the next segment and records the padding.

Segment size is `65024` bytes:

- same as the validated LA EP IN benchmark transfer block;
- multiple of 512-byte USB HS packets;
- below the observed unstable 64KB endpoint transfer size;
- suitable for future per-segment cache sync and direct EP IN scheduling.

For a 4MB PSRAM allocation the usable segment ring is `65024 x 64` bytes.

## Build And Flash

Build passed:

```bash
idf.py build
```

Flashed successfully on `/dev/cu.usbmodem11301`.

## 40MHz Active Channel Sweep

Command shape:

```bash
for ch in 9 10 11 12 13 14 15 16; do
  code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
    --sample-rate-hz 40000000 --seconds 0.05 \
    --active-channels "$ch" --psram-buffer-bytes 4194304 --quiet
done
```

| Active ch | raw_overflow | encode_overflow | psram_overflow | raw queue HWM | frames | frame bytes | encode avg/max us | PSRAM avg/max us |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 9 | 1699 | 0 | 0 | 8/8 | 255 | 237 | 123/1002 | 3/37 |
| 10 | 1717 | 0 | 0 | 8/8 | 237 | 258 | 139/975 | 3/288 |
| 11 | 1736 | 0 | 0 | 8/8 | 218 | 279 | 168/814 | 3/25 |
| 12 | 1744 | 0 | 0 | 8/8 | 210 | 300 | 173/770 | 3/31 |
| 13 | 1753 | 0 | 0 | 8/8 | 201 | 321 | 182/905 | 3/20 |
| 14 | 1759 | 0 | 0 | 8/8 | 195 | 342 | 195/1030 | 4/21 |
| 15 | 1768 | 0 | 0 | 8/8 | 186 | 363 | 199/844 | 4/179 |
| 16 | 1771 | 0 | 0 | 8/8 | 183 | 384 | 210/844 | 4/31 |

All runs observed about 4MB of PARLIO input. The observed rate is about
70-71MB/s because the benchmark rate includes start/stop accounting; earlier
direct-DMA callback-window measurements showed the front-end can reach the
expected 80MB/s class.

## 16ch Rate Sweep

| Sample rate | raw_overflow | encode_overflow | psram_overflow | raw queue HWM | frames | encode avg/max us | encoded rate |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 5MHz | 8 | 0 | 0 | 8/8 | 237 | 97/887 | 8.73MB/s |
| 10MHz | 157 | 0 | 0 | 8/8 | 332 | 112/1127 | 12.00MB/s |
| 20MHz | 697 | 0 | 0 | 8/8 | 280 | 129/1102 | 10.05MB/s |
| 40MHz | 1773 | 0 | 0 | 8/8 | 181 | 206/1075 | 6.56MB/s |

## Normal LA Regression

Normal 5MHz streaming was retested after the benchmark.

- 0.3s capture: clean, `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`.
- 1s capture: final retry clean, `rx_overflow=0`, `comp_overflow=0`,
  `usb_overflow=0`, host throughput `11.17MB/s`.

Two earlier 1s retries immediately after stress testing showed transient comp
queue pressure (`comp_overflow=2528`, then `32`). This looks like the existing
5MHz streaming margin issue rather than PRLE USB use, because the PRLE path does
not submit LA USB transfers and a later 1s retry was clean. It remains a
regression risk to keep watching.

## Conclusion

The standalone path starts and records the intended counters, but it does not
meet the 40MHz x 16ch realtime RLE target.

The overflow location is clear:

- PARLIO/BitScrambler input is active.
- ISR callback rate and partial sizes are as expected.
- Raw queue reaches `8/8` and `raw_overflow` rises.
- RLE encode output does not overflow.
- PSRAM write does not overflow.

So the current bottleneck is before PSRAM write: internal raw block ownership,
ISR copy cadence, and CPU RLE/pack drain rate cannot keep up with the incoming
2048B partial blocks. PSRAM is not the limiting stage for this compressed output.

## Next Recommendation

The next optimization should remove the ISR copy / small raw queue choke point:

- benchmark direct app-owned DMA payload plus block ownership;
- increase effective partial block size if no-gap semantics can be preserved;
- test a pair-channel RLE path that avoids full per-channel unpack for 16ch/4s;
- later add per-segment cache-sync states and LA EP IN transfer from 65024B
  synced segments.
