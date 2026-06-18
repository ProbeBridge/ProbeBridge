# LA Quad Word RLE Local Reproduction - 2026-06-18

## Scope

This run reproduces the `6629f27 Add LA quad word RLE benchmark` results on the local macOS product-profile board after fixing the local generated `sdkconfig` external-BSS issue.

Current local base:

- `5dcd914 la: restore product profile and guard sdkconfig`
- plus local pin/reset workflow fixes described below

## Pin and Reset Fixes Before Retest

The previous product-profile debug marker pins were GPIO2/GPIO3/GPIO4/GPIO5/GPIO9. They were moved away from the current LA data pins, pattern pins, USB pins, and GPIO34..GPIO38 strapping pins:

| Marker | New GPIO |
| --- | ---: |
| callback | GPIO0 |
| segment | GPIO1 |
| stop latency | GPIO10 |
| stop body | GPIO18 |
| start trigger | GPIO19 |

The macOS workflow also now uses USB Serial/JTAG `watchdog-reset` when recovering from ROM/stub after flashing. The previous `hard-reset`/RTS path is not reliable on this board.

Build and flash:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: passed; app re-enumerated automatically after flashing.

## Test Command Shape

The host tool requires global options before the command name:

```bash
/opt/homebrew/opt/python@3.14/bin/python3.14 code/hbprobe/tools/hbprobe_bulk.py \
  --word-path <path> \
  --word-bits 64 \
  --word-buffer-bytes 32320 \
  --word-iterations 20 \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --spi-clock-hz <clock> \
  --spi-burst-bytes <burst> \
  --spi-gap-bits <gap> \
  --timeout-ms 30000 \
  la-word-rle-bench
```

Logs:

```text
capture/6629f27_repro_20260618_after_pinfix/
```

## Dense SPI Synthetic Results

Common settings:

- `sample_rate_hz=40000000`
- `active_channels=16`
- `word_bits=64`
- `word_buffer_bytes=32320`
- `word_iterations=20`
- `spi_clock_hz=10000000`
- `spi_burst_bytes=64`
- `spi_gap_bits=8`
- `bytes_scanned=32256`
- `block_interval_us=404`

| Path | RLE lanes | Raw lanes | Ratio | Avg scan | Max scan | Margin | Result |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `pair-word-direct` | 4 | 4 | 1.929x | 320 us | 360 us | 1.262x | reproduced |
| `pair-word-direct-dual-entropy` | 4 | 4 | 1.929x | 203 us | 224 us | 1.990x | reproduced |
| `quad-word-direct` | 0 | 4 | 1.000x | 108 us | 137 us | 3.740x | reproduced |
| `quad-word-direct-dual-entropy` | 0 | 4 | 1.000x | 88 us | 94 us | 4.590x | reproduced |

The earlier local failure where dual-entropy paths measured around 800-1200 us is gone. That was caused by running the wrong local memory layout / stale generated configuration, not by the benchmark algorithm.

## Sparse SPI Synthetic Results

Changed settings:

- `spi_clock_hz=1000000`
- `spi_burst_bytes=16`
- `spi_gap_bits=128`

| Path | RLE lanes | Raw lanes | Ratio | Avg scan | Max scan | Margin | Result |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `pair-word-direct-dual-entropy` | 1 | 7 | 1.050x | 156 us | 161 us | 2.589x | reproduced |
| `quad-word-direct-dual-entropy` | 0 | 4 | 1.000x | 88 us | 93 us | 4.590x | reproduced |

## Conclusion

`6629f27` is reproduced on this Mac for the quad-word RLE benchmark matrix.

Confirmed:

- byte transform match: `transform_match=1` for all six runs
- benchmark errors: `last_error=0` for all six runs
- idle status after the run: `rx_overflow=0`, `comp_overflow=0`, `usb_overflow=0`
- local internal heap after flash: `internal_largest_free_block=303104`

The current remaining product decision is unchanged from the original `la_quad_word_rle_benchmark_20260618.md` report:

- quad lanes are much faster but lose compression on the current SPI synthetic waveform;
- pair lanes keep useful compression;
- product encoder should keep pair-lane PRLE as the baseline and use quad/grouped lanes only as a selectable grouping policy when channel entropy makes it beneficial.
