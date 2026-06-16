# LA PRLE protocol batch and staging fix - 2026-06-17

## Scope

Base local state: latest local LA commits after the direct-PSRAM DMA, GPIO trigger, entropy auto, and direct-raw gap reports.

This task continued the protocol-batch verification path without changing the normal LA frame protocol, BitScrambler program, RAW/RLE policy, or USB endpoint layout.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `skill/la_protocol_batch_test.py`
- `report/la_protocol_batch_stage3_20260617.md`

Capture artifacts were written under `capture/` for local inspection but are not intended to be committed.

## Firmware changes

### PRLE direct-internal pair channel mapping

Forced one-hot tests showed the direct-internal-pair PRLE path used a rotated raw pair order:

| Source GPIO | Before fix | After fix |
| --- | ---: | ---: |
| GPIO26 | D14 | D0 |
| GPIO27 | D15 | D1 |
| GPIO28 | D0 | D2 |
| GPIO29 | D1 | D3 |

The fix keeps the logical frame channel unchanged and remaps only the raw source pair used by the PRLE encoder:

```c
raw_pair = logical_pair - 1 mod 8
```

The direct raw-buffer path was already correct, so this remap is limited to PRLE direct-internal-pair encode.

### PRLE PSRAM staging depth

SPI initially failed with `psram_overflow=2` and `psram_block_overflow_count=1`.

Root cause: one 65KB PSRAM/USB block needs two 32KB staging buffers. With only two global stages, finalizing one block can leave both stages owned by the writer/DMA2D path, while the encoder immediately tries to open the next block and cannot acquire a stage.

Implemented:

- Keep 2 static 32KB internal DMA stages.
- Allow 3 total stages, so one additional 32KB internal DMA stage is allocated at runtime.
- A 4-stage fully static version failed to link due internal DRAM/BSS pressure.
- A 4-stage runtime version failed to start because two extra 32KB internal DMA allocations exceed the available largest block.

3-stage result: SPI PRLE streaming no longer reports PSRAM/block overflow.

## Host script changes

`skill/la_protocol_batch_test.py` now:

- Uses tracked converter `skill/sr_to_dsview_fast.py`.
- Calls converter with `-o <dsl> --force`.
- Embeds DSView decoder presets for SPI/UART/I2C.
- Separates PWM base clock from counter base clock:
  - `--base-hz` remains for counter.
  - `--pwm-base-hz` defaults to 20MHz.

## Test results

Build: passed.

Flash: passed through `skill/hbprobe-p4-macos-workflow`.

### PRLE one-hot mapping

Output directory:

`capture/la_protocol_batch_20260617_prle_onehot_afterfix`

Result:

- GPIO26 -> D0
- GPIO27 -> D1
- GPIO28 -> D2
- GPIO29 -> D3

### Protocol batch

Command output directory:

`capture/la_protocol_batch_20260617_live_stage3`

| Case | Capture | Decode/convert | Overflow status |
| --- | --- | --- | --- |
| SPI | Pass | sigrok + DSL pass | raw=0, encode=0, psram=0 |
| UART | Pass | sigrok + DSL pass | raw=0, encode=0, psram=0 |
| PWM | Pass | DSL pass | raw=0, encode=0, psram=0 |
| Counter | Capture pass | DSL pass, analyzer reports errors | raw=0, encode=0, psram=0 |

PWM channel frequency estimate from decoded 16-bit samples:

- D0 ~= 19.90MHz
- D1 ~= 9.95MHz
- D2 ~= 5.07MHz
- D3 ~= 2.54MHz

The 20MHz line is at the 40MS/s Nyquist edge, so small phase/count skew is expected.

Counter remains a validation blocker:

- `transition_error_count=3323`
- `run_min/avg/max=3/31.91/40`
- This means the capture path can run, but the current 4-bit counter source/validation is not yet a reliable gap/precision proof.

### Normal 5MHz streaming regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 0.5 --timeout-ms 10000 --quiet
```

Result:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=29/32`
- `raw_direct_pack_avg/max=67/197us`
- PC throughput ~= 11.28 MB/s

## Remaining work

1. Counter/gap validation: fix the counter source or analyzer assumptions before claiming 12-bit/gap-free precision.
2. 44us hole investigation: keep marked as pending until counter validation is reliable.
3. Entropy AUTO product path: continue high-entropy raw-buffer vs PRLE selection work.
4. Protocol expansion:
   - I2C source is not implemented.
   - USB PD needs BMC/CC fixture or firmware source.
   - DP AUX needs front-end and decoder path.
   - MIPI LP needs a suitable source/decoder strategy.

## Conclusion

The immediate protocol-harness blockers were fixed:

- PRLE direct-internal-pair channel order now matches HB LA D0..D3 for GPIO26..29.
- SPI/UART/PWM can be captured, converted to `.sr`/`.dsl`, and decoded where sigrok has a decoder.
- PRLE PSRAM fixed-block streaming no longer fails at SPI block boundaries with the tested 3-stage configuration.

Counter/gap validation remains separate and not yet passed.
