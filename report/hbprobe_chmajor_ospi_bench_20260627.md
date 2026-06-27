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
