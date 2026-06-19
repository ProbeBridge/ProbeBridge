# LA PRLE External Clock Gray/Walking Diagnostics - 2026-06-19

## Base

- Base commit before this work: `9c4f40b la: align direct prle blocks to dma cursor`
- Scope: host/testbench diagnostics only. Main HB LA firmware hot path was not changed.

## Files changed

- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added `--infer-gray-map` and `--infer-gray-map-samples` for streamed PRLE Gray16 diagnostics.
  - In diagnostic mode only, PRLE decode can continue across frame sequence gaps and reports the gaps instead of aborting before status is printed.
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
  - Fixed `flash-current` reset-to-app stage to rediscover the ROM serial port after USB Serial/JTAG re-enumeration.
- `code/esp32p4_tb/main/esp32p4_tb.c`
  - Ported no-gap TX clock handling from the older `hbla_p4tb` baseline:
    - `tx_cfg.flags.clk_gate_en = false`
    - `dma_burst_size = 64`
    - force-route `PARLIO_TX_CLK_PAD_OUT_IDX` to GPIO17 after transmit start.

## TX edge / RX edge status

The TX testbench still uses:

- `shift_edge = PARLIO_SHIFT_EDGE_POS`
- `bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB`
- TX clock output: GPIO17
- HB LA external RX clock input: GPIO16

Earlier DSLogic observation showed falling-edge capture was plausible. In this run, both `rx_sample_edge=pos` and `rx_sample_edge=neg` still showed similar walking16 duplicate rates, so the current remaining issue is not a simple global edge polarity mistake.

## Raw-buffer diagnostics

### 10MHz Gray16 raw-buffer, external clock, neg edge

Command output file:

- `capture/la_prle_graymap_20260619/hb_gray16_10m_extneg_rawbuffer_1mb_tbnogap.sr`
- `capture/la_prle_graymap_20260619/hb_gray16_10m_extneg_rawbuffer_1mb_tbnogap.dsl`

Status:

- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `capture_done=1`
- valid bounded burst

Content validation still failed:

- samples: 526300
- Gray bad transitions: 47802
- transition mask: `0xffff`

### 1MHz Gray16 raw-buffer, external clock, neg edge

Output:

- `capture/la_prle_graymap_20260619/hb_gray16_1m_extneg_rawbuffer_256k.sr`
- `capture/la_prle_graymap_20260619/hb_gray16_1m_extneg_rawbuffer_256k.dsl`

Content validation also failed at 1MHz, which rules out a pure high-speed timing-margin issue.

### 1MHz Walking16 raw-buffer

Outputs:

- `capture/la_prle_graymap_20260619/hb_walking16_1m_extneg_rawbuffer_64k.sr`
- `capture/la_prle_graymap_20260619/hb_walking16_1m_extneg_rawbuffer_64k.dsl`
- `capture/la_prle_graymap_20260619/hb_walking16_1m_extpos_rawbuffer_64k.sr`
- `capture/la_prle_graymap_20260619/hb_walking16_1m_extpos_rawbuffer_64k.dsl`

The decoded samples are one-hot, so the gross 16x4 BitScrambler/host unpacking is working. However the sequence contains inserted duplicates.

Duplicate distribution over a 7679-transition window after discard:

| RX edge | duplicate previous bit1 | duplicate previous bit10 | jump examples |
| --- | ---: | ---: | --- |
| neg | 76 | 448 | `(0x0002 -> 0x0008, expected 0x0004)`, `(0x0400 -> 0x0002, expected 0x0800)` |
| pos | 80 | 447 | `(0x0002 -> 0x0008, expected 0x0004)` |

Interpretation:

- BitScrambler output already contains the duplicates; this is not caused by `.sr` or `.dsl` conversion.
- The dominant fault is around bit10/bit11 progression, i.e. the physical/testbench chain around:
  - TX D10: `GPIO22 -> LA10/GPIO49`
  - TX D11: `GPIO6 -> LA11/GPIO50`
- A smaller fault is around bit1/bit2 progression:
  - TX D1: `GPIO27 -> LA1/GPIO40`
  - TX D2: `GPIO28 -> LA2/GPIO41`

## PRLE diagnostic result

10MHz PRLE direct-internal-block with streamed decode produced device-side overflow and host-side sequence gaps:

- `encode_overflow=4`
- host block sequence errors: 4
- frame sequence gaps: `2->4`, `7->9`, `12->14`, `21->23`

This run is not a clean PRLE performance test because the source/physical walking/Gray validation is not yet clean.

## Build / flash

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `python3 -m py_compile skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`: pass
- `code/esp32p4_tb`: `idf.py build`: pass
- Flashed TX testbench to `/dev/cu.usbmodem11401`: pass

## Conclusion

Current failure is before PRLE product-path validation. The front-end raw buffer can capture without driver/overflow errors, but the captured walking16 content shows repeat errors concentrated on specific adjacent channel transitions. This points to the external TX/test wiring or specific TX/RX pin path, not the PRLE encoder.

## Next steps

1. Physically verify or replace the suspicious links first:
   - `GPIO22 -> GPIO49`
   - `GPIO6 -> GPIO50`
   - `GPIO27 -> GPIO40`
   - `GPIO28 -> GPIO41`
2. Rerun 1MHz `walking16` raw-buffer until duplicate counts are zero after startup discard.
3. Then run `walking16` at 5/10/20/40MHz with sample rate equal to TX clock for direct external-clock validation.
4. Only after walking16 is clean, rerun Gray16 PRLE mixed RAW/RLE validation and 40MHz PRLE product-path tests.
