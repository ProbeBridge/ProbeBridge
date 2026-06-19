# LA 40 MHz Adversarial MIX Limit - 2026-06-19

## Goal

Validate the 40 MHz PRLE `MIX` channel limit with a more adversarial input than
`counter16`. The test keeps the HBProbe product capture path unchanged:

- PARLIO RX + BitScrambler
- direct internal DMA block slots
- two-worker PRLE block encoder
- 30 MiB PSRAM block ring
- fake two-EP USB drain for capture-side isolation

Normal LA streaming, PRLE frame format, BitScrambler program, USB aggregation,
and RLE/RAW policy were not changed.

## Files Changed

- `code/esp32p4_tb/main/esp32p4_tb.c`
  - added TX testbench pattern `advmix16`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
  - allowed `tb-pattern advmix16`
- `docs/hb_probe_node_product_spec.md`
  - updated 40 MSps MIX product guidance
- `report/la_40mhz_adversarial_mix_limit_20260619.md`

## Test Pattern

`advmix16` is a 16-bit PARLIO TX source running at 40 MHz. It changes the full
16-bit sample every 64 samples:

```text
one PRLE pair-u64 word ~= 32 samples
advmix16 run length ~= 2 pair-u64 words
```

This is intentionally denser than idle/SPI-chip-select style signals and is
intended to exercise the near-threshold RLE/MIX path. The first attempted
pair-byte pattern was rejected by entropy as RAW for all pairs, so the final
pattern uses full-width 64-sample runs.

## Commands

Start TX testbench:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern advmix16 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

Representative HBProbe command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --payload-bytes 193536 \
  --sample-rate 40000000 \
  --active-channels <N> \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes <8388608-or-24000000> \
  --psram-buffer-bytes 31457280 \
  --fake-usb-stream --stream-ep-count 2 \
  --stream-drain-seconds 1 \
  --quiet --no-active-status-poll --timeout-ms 30000
```

Raw result JSON was saved locally under:

- `capture/advmix16_40mhz_prle_sweep_v2_20260619.json`
- `capture/advmix16_40mhz_prle_boundary_20260619.json`
- `capture/advmix16_40mhz_prle_long_10_12_20260619.json`

## 8 MiB Sweep

| Active channels | Return | raw ovf | Queue high | Frames | RLE frames | RAW frames | total avg/max us | encode avg/max us | Last RLE mask | Last RAW mask | Ratio x1000 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- | ---: |
| 2 | 0 | 0 | 2/5 | 260 | 0 | 260 | 155/709 | 92/342 | `0x00` | `0x01` | 998 |
| 4 | 0 | 0 | 3/5 | 260 | 130 | 260 | 186/810 | 110/319 | `0x00` | `0x03` | 1620 |
| 6 | 0 | 0 | 3/5 | 260 | 260 | 260 | 321/1055 | 262/903 | `0x02` | `0x05` | 2792 |
| 8 | 0 | 0 | 2/5 | 260 | 130 | 260 | 339/833 | 263/653 | `0x0a` | `0x05` | 1364 |
| 10 | 0 | 0 | 3/5 | 260 | 130 | 260 | 374/1034 | 301/978 | `0x0a` | `0x15` | 1257 |
| 12 | 0 | 0 | 3/5 | 260 | 130 | 260 | 423/1578 | 343/1506 | `0x00` | `0x3f` | 1165 |
| 14 | 0 | 0 | 4/5 | 260 | 130 | 260 | 483/1236 | 374/947 | `0x0a` | `0x75` | 1086 |
| 16 | 2 | 1953 | 5/5 | 217 | 215 | 217 | 838/1722 | 719/1636 | `0x0a` | `0xf5` | 1035 |

The 8 MiB sweep is useful for quick boundary finding but is not sufficient for
product default policy: 14/15ch can pass short captures and fail longer ones.

## 24 MB Boundary Tests

| Active channels | Return | raw ovf | Queue high | Frames | total avg/max us | encode avg/max us | Worker avg us | Last RLE mask | Last RAW mask | Result |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- | --- | --- |
| 10 | 0 | 0 | 3/5 | 744 | 220/1075 | 147/998 | 593/245 | `0x0a` | `0x15` | pass |
| 12 | 0 | 0 | 5/5 | 744 | 651/1540 | 514/1461 | 711/793 | `0x0a` | `0x35` | pass, low margin |
| 14 | 2 | 5722 | 5/5 | 676 | 661/1627 | 599/1551 | 736/877 | `0x0a` | `0x75` | fail |
| 15 | 2 | 5826 | 5/5 | 621 | 762/1713 | 664/1627 | 841/959 | `0x0a` | `0xf5` | fail |

16ch already failed in the 8 MiB sweep and was not a candidate for long-test
pass.

## Interpretation

At 40 MHz, one direct raw block arrives about every 403 us. With two block
workers, a worker nominally has about 806 us for alternating blocks. The
adversarial MIX path can exceed this budget when enough pairs enter expensive
short-run RLE. Once the worker cadence falls behind, the direct raw queue reaches
5/5 and `raw_overflow`/`direct_overwrite_risk_count` rises.

The failure is capture/encode cadence, not PSRAM write or USB:

- `encode_overflow = 0`
- `psram_overflow = 0`
- fake USB submit/complete stays clean
- failed rows show `raw_overflow` and raw queue high watermark `5/5`

## Product Guidance

For the current P4-only PRLE implementation:

- 40 MSps x 16ch should default to RAW/bounded PSRAM capture.
- 40 MSps explicit MIX should be conservative:
  - 10ch: recommended conservative limit under adversarial short-run input.
  - 12ch: user opt-in / low-margin; passed 24 MB but hit raw queue high `5/5`.
  - 14ch+: not product-safe for MIX by default; force more pairs to RAW or lower
    sample rate.
- Existing host default governor remains appropriate because it does not enable
  MIX by default at 40 MHz.

## Build/Test Result

- TX testbench `idf.py build`: pass
- TX testbench flash to serial `30:ED:A0:E3:10:EF`: pass
- HBProbe product firmware was not rebuilt in this task; capture-side code was
  unchanged from the latest local committed state.

## Next Work

1. Add a PC-side policy table/warning for 40 MSps pair-level RAW/MIX overrides.
2. Add optional host-side per-pair entropy preview using captured raw-buffer
   windows, so UI can suggest RAW for expensive pairs.
3. Continue optimizing the expensive short-run RLE path only if 12ch+ 40 MHz MIX
   becomes a product requirement.
