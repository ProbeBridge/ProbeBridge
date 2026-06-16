# LA PRLE mixed RAW/RLE internal and external clock test

Date: 2026-06-17

Base commit: `0815f9c la: add source-clocked gray counter validation`

## Goal

Run the real LA product PRLE path and measure mixed RAW/RLE behavior, not an
offline estimate:

`PARLIO RX -> BitScrambler -> internal DMA block -> 2ch-pair u64 PRLE -> PSRAM fixed blocks -> LA EP85/EP86`

Both LA clock modes must be covered:

- internal sampling clock
- external RX clock on GPIO16, driven by the pattern TX clock GPIO17

## Changes

- PRLE bench/product path now uses the same clock selection state as raw-buffer
  capture.
- `hbprobe_bulk.py la-parlio-rle-psram-bench` now sends `--rx-clock`,
  `--rx-clk-gpio`, and `--rx-sample-edge` before starting PRLE.
- Host/firmware PRLE frame format was not changed.

Files changed:

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `report/todo.md`

`report/todo.md` also records the next task: use D15/LA15 as trigger input and
test trigger behavior in idle, raw-buffer, and PRLE paths.

## Test setup

Input source:

- Pattern: `counter15clk`
- Pattern clock: 10MHz
- D0..D14 carry counter bits
- D15 is not driven as data
- GPIO17 TX clock is connected to GPIO16 for external RX clock tests
- GPIO17 is also connected to LA15/GPIO11 as sampled D15 clock monitor

PRLE settings:

- active channels: 16
- target raw bytes: 8,388,608
- PRLE mode: `direct-internal-pair`
- direct payload: 32,768 bytes, one 32KB block
- PSRAM ring: 8,388,608 bytes
- USB stream: 2 endpoints, EP85 + EP86
- USB block size: 65,024 bytes

## Results

### Summary

| Clock mode | Raw encoded | PRLE block payload | USB block bytes | RAW/RLE records | Payload compression | USB-block compression | Required USB block rate | Overflow |
| --- | ---: | ---: | ---: | --- | ---: | ---: | ---: | --- |
| Internal 10MHz | 8,388,608 B | 3,202,400 B | 3,381,248 B | RLE 75.0%, RAW 25.0% | 2.65:1 | 2.48:1 | 7.87 MB/s | none |
| External 10MHz | 8,388,608 B | 3,589,875 B | 4,161,536 B | RLE 63.5%, RAW 36.5% | 2.36:1 | 2.02:1 | 9.71 MB/s | none |

`Payload compression` excludes PRLE frame/block padding. `USB-block
compression` includes the 65,024-byte fixed block stream sent over USB,
including block headers and padding.

### Internal clock, 10MHz

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind counter15clk --base-hz 10000000

python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-pair \
  --sample-rate 10000000 \
  --active-channels 16 \
  --target-bytes 8388608 \
  --psram-buffer-bytes 8388608 \
  --payload-bytes 32768 \
  --rx-clock internal \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-chunk-size 65024 \
  --prle-output capture/la_prle_mixed_actual_20260617/counter15clk_10m_internal_prle_blocks.bin
```

Device status:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_overwrite_risk_count=0`
- `frame_count=256`
- `last_rle_mask=0x00f3`
- `last_raw_mask=0x000c`
- `encode_avg/max=430/904 us`
- `total_avg/max=472/1146 us`
- `bytes_written=3,202,400`
- `usb_stream_submit/complete=52/52`
- `usb_stream_claim/xfer/stale=0/0/0`

Parsed PRLE blocks:

- blocks: 52
- frames: 256
- RLE records: 1,536
- RAW records: 512
- RLE payload bytes: 1,068,384
- RAW payload bytes: 2,097,152
- frame headers: 12,288 B
- channel headers: 24,576 B
- block padding: 175,520 B
- common mask: `rle=0xf3, raw=0x0c`

### External clock, 10MHz

Command difference:

```bash
--rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg
```

Device status:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_overwrite_risk_count=0`
- `frame_count=256`
- `last_rle_mask=0x0073`
- `last_raw_mask=0x008c`
- `encode_avg/max=404/897 us`
- `total_avg/max=466/1210 us`
- `bytes_written=3,589,875`
- `usb_stream_submit/complete=64/64`
- `usb_stream_claim/xfer/stale=0/0/0`

Parsed PRLE blocks:

- blocks: 64
- frames: 256
- RLE records: 1,300
- RAW records: 748
- RLE payload bytes: 489,203
- RAW payload bytes: 3,063,808
- frame headers: 12,288 B
- channel headers: 24,576 B
- block padding: 567,565 B
- masks:
  - `rle=0x73, raw=0x8c`: 236 frames
  - `rle=0x7b, raw=0x84`: 20 frames

## USB Notes

For these short captures, the host-side elapsed time includes stop/drain time,
so the printed `prle-usb-host` average is lower than the steady data-generation
rate. The meaningful product sizing numbers are:

- Internal 10MHz: fixed USB block stream requires about 7.87 MB/s.
- External 10MHz: fixed USB block stream requires about 9.71 MB/s.

Both are well below the previously measured single/dual LA EP capacity. The
USB stream itself completed cleanly in both tests, with no claim, transfer, stale
completion, header, sequence, or duplicate errors.

## 20MHz/40MHz Observations

The current build only has one 32KB direct internal payload block available in
this test configuration. That is enough for clean 10MHz tests, but it is not the
final 40MHz product buffer geometry.

Additional observations:

- 20MHz internal/external tests with the P4-generated counter source tended to
  alias into fully-RLE captures, so they are not useful for mixed ratio
  characterization.
- 40MHz with `gray15clk` can run through PRLE/PSRAM/USB, but with one direct
  block it reports `raw_overflow`; this is a direct payload depth limitation, not
  a USB failure.
- The pending PRLE task list still needs "expand direct internal payload blocks"
  before 40MHz mixed RAW/RLE can be characterized cleanly as a continuous product
  mode.

## Output files

- `capture/la_prle_mixed_actual_20260617/counter15clk_10m_internal.log`
- `capture/la_prle_mixed_actual_20260617/counter15clk_10m_internal_prle_blocks.bin`
- `capture/la_prle_mixed_actual_20260617/counter15clk_10m_external.log`
- `capture/la_prle_mixed_actual_20260617/counter15clk_10m_external_prle_blocks.bin`

## Conclusion

The real PRLE product path supports both internal and external clock modes after
this patch. At 10MHz x 16ch, mixed RAW/RLE capture, PSRAM staging, and 2x LA EP
USB streaming all complete without overflow.

The compression ratio depends on clocking and source alignment:

- internal clock: about 2.48:1 after USB fixed-block overhead
- external clock: about 2.02:1 after USB fixed-block overhead

The next product blocker for higher rates is direct internal payload depth. A
single 32KB direct block is too shallow for robust 40MHz mixed capture; the next
implementation step should recover or statically reserve enough internal DMA RAM
for multiple 32KB direct blocks, then repeat this same internal/external test at
20MHz and 40MHz.
