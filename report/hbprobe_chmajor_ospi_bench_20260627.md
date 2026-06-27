# HBProbe channel-major encoder / OSPI RX bench

Date: 2026-06-27

## Goal

Add independent benchmark paths for the next LA data-flow decision, without changing the current PARLIO RX -> BitScrambler -> encoder product path:

1. Channel-major encoder benchmark: prefill one raw block with worst-case channel-major samples, then measure RLE/raw mix encode time without PARLIO/BitScrambler gather cost.
2. OSPI RX benchmark: no FPGA is connected yet, so measure GPSPI2 RX DMA into internal RAM only.

## Files

- Device benchmark: `code/hbprobe/main/hb_la_chmajor_bench.c`
- Device header: `code/hbprobe/main/hb_la_chmajor_bench.h`
- Host standalone CLI: `code/hbprobe/tools/hb_la_chmajor_bench.py`
- Minimal integration:
  - `code/hbprobe/main/CMakeLists.txt`
  - `code/hbprobe/main/hbprobe_usb.h`
  - `code/hbprobe/main/main.c`

The host tool intentionally does not import `hbprobe_bulk.py`.

## Channel-major block assumption

Default block layout is channel-major:

- channels: 16
- words per channel: 252
- word size: u64
- block size: `16 * 252 * 8 = 32256` bytes

For channel `ch`, the lane is:

```text
raw[(ch * words_per_channel + word_index) * 8 ... +7]
```

This means each channel is already a continuous u64 sample stream. The benchmark therefore removes the old CPU gather/shift/or cost and measures the encoder-side scan and emit cost.

## Benchmark results

Firmware was built and flashed on the ESP32-P4 board. Build checks:

- `python3 -m py_compile code/hbprobe/tools/hb_la_chmajor_bench.py`: pass
- `git diff --check`: pass
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`: pass
- flashed with `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`

### Encoder, worst-case raw fallback

Command:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py encoder --iterations 1024 --pattern 1 --json
```

Result:

- block: 32256 bytes
- iterations: 1024
- completed: 1024
- encode min/avg/max: 194 / 195 / 234 us per block
- input throughput: 163.952 MB/s
- output bytes per block: 32400
- raw fallback channels: 16
- RLE channels: 0

This meets the expected raw-block cadence target with large margin if upstream provides channel-major data directly.

### Encoder, all-zero RLE case

Command:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py encoder --iterations 1024 --pattern 3 --json
```

Result:

- encode min/avg/max: 237 / 238 / 246 us per block
- input throughput: 134.606 MB/s
- output bytes per block: 400
- raw fallback channels: 0
- RLE channels: 16

The all-zero RLE case is slower than raw fallback in this temporary bench because it emits per-run records after scanning. This is acceptable for the decision point because the main question was whether channel-major input removes the CPU gather bottleneck.

### OSPI RX DMA, 40 MHz

Default command requested DDR + octal flags:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 40000000 --spi-chunk-bytes 32256 --json
```

Result:

- chunk: 32256 bytes
- completed: 256
- RX min/avg/max: 830 / 830 / 840 us
- throughput: 38.769 MB/s
- config flags: `0x3` (DDR requested + octal requested)
- transaction flags: `0x00000c00`

SDR octal comparison:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 40000000 --spi-chunk-bytes 32256 --sdr --json
```

Result:

- RX min/avg/max: 829 / 830 / 839 us
- throughput: 38.773 MB/s
- config flags: `0x2` (octal requested)

Single-line comparison:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 64 --spi-clock-hz 40000000 --spi-chunk-bytes 32256 --single --json
```

Result:

- RX min/avg/max: 6475 / 6475 / 6484 us
- throughput: 4.980 MB/s

The single-line vs octal result confirms the benchmark is measuring data width correctly. The DDR flag does not change throughput.

### OSPI RX DMA, 80 MHz octal SDR

Command:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 80000000 --spi-chunk-bytes 32256 --sdr --json
```

Result:

- RX min/avg/max: 426 / 427 / 436 us
- throughput: 75.300 MB/s

Default DDR flag at 80 MHz:

- RX min/avg/max: 426 / 427 / 436 us
- throughput: 75.310 MB/s

So the current verified `spi_master` path can approach 80 MB/s using 80 MHz octal SDR, but not 40 MHz octal DDR.

## Pitfalls / findings

- `SPI_TRANS_MODE_OCT` is active: the transaction flags are `0x00000c00`, and single-line is about 1/8 of octal throughput.
- `SPI_DEVICE_DDRCLK` is not wired through the current IDF 6.2 GPSPI master implementation. Local source check shows only the macro definition in `driver/spi_master.h`; no driver/HAL usage was found.
- ESP32-P4 GPSPI2 register definitions do expose DTR fields, including `clk_data_dtr_en` and `data_dtr_en`, but the public `spi_master` path does not set them.
- Because no FPGA is connected, OSPI RX data content is not meaningful. The checksum only forces the CPU to touch the DMA buffer after transfer.
- The current OSPI benchmark is therefore a validated octal SDR RX DMA bandwidth benchmark. A true DDR RX benchmark needs a separate low-level GPSPI2 register path or another supported peripheral path.

## Next recommendation

Use the channel-major encoder result as evidence that an FPGA/channel-major frontend can remove the current CPU gather bottleneck. For OSPI, decide whether the product can accept 80 MHz octal SDR, or add a next gate to implement and validate a low-level GPSPI2 DTR/DDR RX path before assuming 40 MHz DDR can deliver 80 MB/s.

## Update: GPSPI2 DTR path

After checking the ESP32-P4 errata and TRM again, the GPSPI2 DTR issue was not an erratum:

- Official ESP32-P4 errata v1.2, dated 2026-04-20, has no GPSPI/GPSPI2/SPI DTR/DDR defect entry: https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32p4/index.html
- The only nearby DMA erratum found, DMA-767, is for AHB DMA memory-to-memory channel 0 and does not apply to GPSPI RX DMA.
- The ESP32-P4 TRM says GP-SPI2 supports DTR in 1/2/4/8-bit modes. It also notes GP-SPI2 can output DQS but cannot receive DQS, so an external source must use fixed timing/dummy rather than returned DQS.

Implementation was kept in the independent benchmark path only; IDF was not modified.

### Implementation detail

The IDF `spi_master` path still does not wire `SPI_DEVICE_DDRCLK` into GPSPI2 DTR registers. The benchmark now uses the transaction `pre_cb`, after IDF has prepared the DMA descriptor and before `spi_hal_user_start()`, to set:

- `GPSPI2.user.opi_mode`
- `GPSPI2.misc.clk_data_dtr_en`
- `GPSPI2.misc.data_dtr_en`
- `GPSPI2.misc.cmd_dtr_en` / `addr_dtr_en` when command/address phases are enabled

The key pitfall is data bit length. With DTR enabled, `GPSPI2.ms_dlen.ms_data_bitlen` must be set to half of the DMA bit length. IDF normally ties `rxlength` to both `ms_dlen` and RX DMA descriptor length, so the benchmark keeps the DMA descriptor at the full chunk size and overrides only `ms_dlen` in `pre_cb`.

The host CLI now makes this the default DTR behavior. Use `--dtr-full-bitlen` only as a diagnostic comparison.

### Validation

The benchmark also performs one unmeasured sentinel RX after the timed loop: it fills the whole RX buffer with an index-dependent pattern, runs one more transfer, then counts bytes still equal to the sentinel. Counts near `chunk / 256` are expected random collisions and indicate the full DMA buffer was written.

Commands and results:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 40000000 --spi-chunk-bytes 32256
```

- throughput: 75.001 MB/s
- RX min/avg/max: 427 / 428 / 438 us
- flags: `0x00000007` (DDR + octal + DTR half-bitlen)
- `misc=0x0003003e`, `user=0x10004050`, `ms_dlen=0x0001f7ff`
- sentinel unchanged: 254 bytes
- final post-flash repeat: 74.955 MB/s, RX avg 428 us, sentinel unchanged 254 bytes

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 40000000 --spi-chunk-bytes 32256 --dtr-full-bitlen
```

- throughput: 38.703 MB/s
- RX min/avg/max: 831 / 831 / 840 us
- flags: `0x00000003` (DDR + octal, full bitlen diagnostic)
- `ms_dlen=0x0003efff`
- sentinel unchanged: 126 bytes

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 80000000 --spi-chunk-bytes 32256
```

- throughput: 141.246 MB/s
- RX min/avg/max: 226 / 226 / 236 us
- flags: `0x00000007`
- sentinel unchanged: 190 bytes

Read-like phases are not required for the DTR data-rate improvement, but were also checked:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 40000000 --spi-chunk-bytes 32256 --spi-cmd-bits 16 --spi-addr-bits 32 --spi-dummy-bits 8 --dtr-half-bitlen
```

- throughput: 74.876 MB/s
- `misc=0x000f003e`, confirming cmd/addr/data DTR bits were all set

### Current conclusion

GPSPI2 octal DTR RX to internal RAM is usable in this benchmark without changing IDF. For the FPGA path, 40 MHz octal DTR provides roughly 75 MB/s measured DMA throughput for 32256-byte chunks, and 80 MHz octal DTR reaches about 141 MB/s in the same internal-RAM RX test. The remaining product risk is external timing/SI with a real FPGA source, especially because GPSPI2 cannot receive DQS.

## Update: concurrent OSPI DTR + encoder + DMA2D PSRAM bench

Added an independent combined mode to `hb_la_chmajor_bench`:

- OSPI DTR RX runs at SCK 80 MHz by default.
- OSPI writes into a 4-block internal raw ring.
- Encoder reads a separate fifth internal raw block that is prefilled with worst-case channel-major data.
- Encoder releases one OSPI raw-ring slot immediately after CPU block encode completes, then writes the encoded frame to PSRAM through DMA2D.
- Host command: `python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-encoder --workers {1,2}`.

Important implementation pitfall: the first combined attempt started the OSPI task first and gave it higher priority than the encoder. At 80 MHz DTR it filled all four raw-ring slots before the encoder got useful runtime, producing a false overflow. The benchmark now starts encoder workers first, pins OSPI to core0, pins worker0 to core1, and gives encoder tasks slightly higher priority than the OSPI producer.

### Reference single-path repeats

OSPI-only, current firmware:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-rx --iterations 256 --spi-clock-hz 80000000 --spi-chunk-bytes 32256
```

- completed: 256 / 256
- RX min/avg/max: 227 / 227 / 236 us
- throughput: 140.477 MB/s
- flags: `0x00000007`
- `ms_dlen=0x0001f7ff`

Encoder-only, current firmware:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py encoder --iterations 256
```

- completed: 256 / 256
- encode min/avg/max: 185 / 186 / 199 us
- output bytes per block: 32400
- raw fallback channels: 16

### Combined, single worker

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-encoder --workers 1 --iterations 256 --spi-clock-hz 80000000 --spi-chunk-bytes 32256
```

- result: error, raw ring overflow
- encoded blocks before stop: 4 / 256
- OSPI blocks before stop: 7 / 256
- raw ring high watermark: 4 / 4
- encode min/avg/max: 189 / 190 / 194 us
- OSPI RX min/avg/max: 228 / 230 / 235 us
- DMA2D write avg/max: 83 / 85 us
- total encode+DMA2D wall avg/max: 957 / 966 us

Conclusion: single worker is not a viable 80 MHz DTR combined path with this release-after-encode model. It can encode quickly, but one worker cannot cycle through encode + DMA2D + cache maintenance fast enough to keep the 4-block raw ring below overflow.

### Combined, dual worker

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-encoder --workers 2 --iterations 256 --spi-clock-hz 80000000 --spi-chunk-bytes 32256
```

- result: pass
- completed encoder blocks: 256 / 256
- completed OSPI blocks: 256 / 256
- raw ring high watermark: 2 / 4
- raw ring overflow: 0
- encode min/avg/max: 201 / 204 / 535 us
- OSPI RX min/avg/max: 228 / 229 / 244 us
- DMA2D write avg/max: 86 / 402 us
- total encode+DMA2D wall avg/max: 968 / 1399 us
- input bytes: 8257536
- output bytes: 8294400

Conclusion: dual worker can keep the 4-block raw ring from overflowing at OSPI DTR SCK 80 MHz when release happens at CPU encode completion. However, the full per-block wall time remains much larger than `encode_us + dma2d_us` because the current DMA2D helper also does post-DMA cache synchronization before returning. This means the raw-ring producer is safe in this synthetic test, but PSRAM writer latency still needs separate attention if the product path uses a limited output-stage pool instead of a large PSRAM destination span.

## Update: single-worker OSPI DTR frequency limit

Goal: find the highest requested OSPI DTR SCK that lets the single-worker combined benchmark complete without raw-ring overflow.

Command shape:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-encoder --workers 1 --iterations 256 --spi-clock-hz <hz> --spi-chunk-bytes 32256
```

Results:

| Requested SCK | Result | Raw ring | OSPI RX avg | Notes |
| --- | --- | --- | --- | --- |
| 80 MHz | overflow | 4/4 | 242 us | stopped after 4 encoded / 7 OSPI blocks |
| 60 MHz | overflow | 4/4 | 297 us | stopped after 4 encoded / 7 OSPI blocks |
| 55 MHz | overflow | 4/4 | 298 us | stopped after 5 encoded / 8 OSPI blocks |
| 53.40 MHz | overflow | 4/4 | 298 us | stopped after 4 encoded / 7 OSPI blocks |
| 53.33 MHz | pass | 2/4 | 432 us | 256 / 256 blocks |
| 53.30 MHz | pass | 2/4 | 432 us | 256 / 256 blocks |
| 53.00 MHz | pass | 2/4 | 432 us | 256 / 256 blocks |
| 50 MHz | pass | 2/4 | 432 us | 256 / 256 blocks |
| 48 MHz | pass | 2/4 | 364 us | 256 / 256 blocks |
| 40 MHz | pass | 2/4 | 432 us | 256 / 256 blocks |

Longer confirmation at the highest passing request:

```text
python3 code/hbprobe/tools/hb_la_chmajor_bench.py ospi-encoder --workers 1 --iterations 512 --spi-clock-hz 53330000 --spi-chunk-bytes 32256
```

- result: pass
- completed encoder blocks: 512 / 512
- completed OSPI blocks: 512 / 512
- raw ring high watermark: 2 / 4
- raw ring overflow: 0
- encode min/avg/max: 187 / 188 / 195 us
- OSPI RX min/avg/max: 431 / 432 / 456 us
- DMA2D write avg/max: 83 / 90 us
- total encode+DMA2D wall avg/max: 955 / 973 us

Conclusion: for this single-worker synthetic combined path, the highest safe requested SCK is about `53.33 MHz`; `53.34 MHz` already jumps to the next faster GPSPI divider result and overflows the 4-block raw ring. The practical safe setting should be treated as the divider plateau that reports about `432 us` per 32256-byte OSPI block, not as a continuous analog frequency. A conservative product test point is therefore `50 MHz` requested SCK or lower for single worker; dual worker remains required for the 80 MHz DTR target.
