# LA TX Drive Strength / Reflection Test - 2026-06-19

## Base

- Base commit: `39dc661 la: add prle gray mapping diagnostics`
- Scope: second-P4 TX testbench and host helper only. HB LA firmware hot path was not changed.

## Change

### TX testbench

`code/esp32p4_tb/main/esp32p4_tb.c`

- Added per-command GPIO drive strength control:
  - `gray16 <freq_hz> [data_drive] [clk_drive]`
  - `counter16 <freq_hz> [data_drive] [clk_drive]`
  - `counter8 <freq_hz> [data_drive] [clk_drive]`
  - `walking16 <freq_hz> [data_drive] [clk_drive]`
- Drive caps are `0..3`.
- Default changed to `data_drive=1`, `clk_drive=1` instead of always forcing drive cap 3.
- `tb_force_tx_clk_output()` now uses the configured clock drive cap.

### macOS helper

`skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

- `tb-pattern` now accepts:
  - `--data-drive 0..3`
  - `--clk-drive 0..3`
- The helper sends drive caps in the same serial command as the pattern start, because opening the USB Serial/JTAG console can reset the TX board.

### Docs

`code/esp32p4_tb/README.md`

- Documented optional drive caps and current recommendation.

## Build / flash

- `python3 -m py_compile skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`: pass
- `code/esp32p4_tb`: `idf.py build`: pass
- Flashed TX testbench to `/dev/cu.usbmodem11401`: pass

## Walking16 raw-buffer validation

Test command shape:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern walking16 --frequency-hz <freq> --data-drive <d> --clk-drive <d>

python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate <freq> --payload-bytes 4194304 --target-bytes 1048576 \
  --rx-bytes 32768 --rx-clock external --rx-clk-gpio 16 \
  --rx-sample-edge neg --read-window first --read-all \
  --output capture/la_drive_strength_20260619/...raw \
  --sr-output capture/la_drive_strength_20260619/...sr --quiet
```

Validation window: discard 512 and 2048 samples, then check 65535 transitions for the expected one-hot walking sequence.

| TX clock / sample rate | drive data/clk | raw-buffer status | checked transitions | duplicate | jump |
| ---: | ---: | --- | ---: | ---: | ---: |
| 1MHz | 0/0 | clean | 4095 | 0 | 0 |
| 1MHz | 1/1 | clean | 4095 | 0 | 0 |
| 1MHz | 2/2 | clean | 4095 | 0 | 0 |
| 1MHz | 3/3 | clean | 4095 | 0 | 0 |
| 10MHz | 0/0 | clean | 65535 | 0 | 0 |
| 10MHz | 1/1 | clean | 65535 | 0 | 0 |
| 20MHz | 0/0 | clean | 65535 | 0 | 0 |
| 20MHz | 1/1 | clean | 65535 | 0 | 0 |
| 40MHz | 0/0 | clean | 65535 | 0 | 0 |
| 40MHz | 1/1 | clean | 65535 | 0 | 0 |

Generated DSView files include:

- `capture/la_drive_strength_20260619/hb_walking16_40000000_drive00.dsl`
- `capture/la_drive_strength_20260619/hb_walking16_40000000_drive11.dsl`

## Gray16 raw-buffer validation

40MHz Gray16 with `data_drive=0`, `clk_drive=0`:

- Output: `capture/la_drive_strength_20260619/hb_gray16_40m_drive00.sr`
- DSView: `capture/la_drive_strength_20260619/hb_gray16_40m_drive00.dsl`
- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- valid bounded burst
- Gray validation after discard 2048:
  - checked transitions: 524251
  - bad transitions: 0
  - `transition_mask=0xffff`
  - missing required transitions: 0
- Gray map inference:
  - mapped bits: 16/16
  - conflicts: 0
  - non-onehot transitions: 0
  - exact: 65536/65536

## PRLE follow-up observation

A 40MHz Gray16 PRLE direct-internal-block run after the drive fix showed:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- USB submit/complete: 32/32
- PRLE frame sequence gaps: 0
- Host Gray continuity still failed after the first block.

This is now a PRLE/sample-ordering issue, not the jumper-wire signal-integrity problem. The frame map showed frame sequence order and block index order diverging, e.g. frame sequence 1 came from a later physical block index than frame sequence 2. The next product-path fix should make PRLE output sequence follow raw acquisition order, or include enough sequence metadata for the host to reassemble by acquisition order.

## Conclusion

Lowering drive strength is effective and safe in this setup. The previous walking16 duplicate errors are gone at 1/10/20/40MHz. Use `data_drive=0, clk_drive=0` as the preferred crossed-Dupont testbench setting, with `1/1` as the fallback if a specific board/cable setup needs more edge strength.

The current blocker has moved from physical signal quality to PRLE block/frame ordering in the two-worker direct-internal-block path.

## Next step

Fix PRLE product-path ordering: preserve acquisition sequence through dual-worker encoding and PSRAM block finalization, then rerun 40MHz Gray16 PRLE continuity validation.
