# LA BitScrambler 3b5d7cbd Mapping Check - 2026-06-18

## Summary

The 16-channel BitScrambler lane program was checked against:

`3b5d7cbd77ad680d8c348c090d8a7ade2085bac3`

Result: `code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm` is now byte-for-byte identical to that commit.

SHA-256:

- target commit file: `e8f053e48f0322202707e66ae73196a9c0978f3462107c0745e9e06cc917460f`
- working tree file: `e8f053e48f0322202707e66ae73196a9c0978f3462107c0745e9e06cc917460f`

This is also the same mapping present in the recent baseline commits `b76e74a` and `6629f27`: mostly physical lane order with only LA CH2/CH3 swapped.

## Code Change

No remaining diff exists in the BitScrambler source after restoring it to the target mapping.

One firmware fix remains in this working tree:

- `code/hbprobe/main/hbprobe_la.c`
  - `hbprobe_la_hw_pattern_start()` now calls `esp_cache_msync(..., ESP_CACHE_MSYNC_FLAG_DIR_C2M)` before `parlio_tx_unit_transmit()` for static PARLIO TX pattern payloads.
  - This makes the static density/counter payload path consistent with the dynamic counter payload path.

## Build / Flash

- `source /Users/franklong/esp/esp-idf/export.sh && idf.py -C code/hbprobe build`: PASS
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`: PASS
- post-flash `la-status`: PASS

## Validation

Tested after flashing with the 3b5d7cbd BitScrambler mapping:

- `density-lowclk`, `direct-internal-pair`, external RX clock, 40 MHz, short target, negative edge
- `density-lowclk`, `direct-internal-pair`, external RX clock, 40 MHz, short target, positive edge
- `density-lowclk`, `direct-internal-pair`, external RX clock, 5/10/20 MHz, short target
- `density-mixedclk`, `direct-internal-pair`, external RX clock, 40 MHz

All tested live captures still reported:

- `rle_frames=0`
- `raw_frames>0`
- `raw_mask=0x00ff`
- entropy precheck: all pairs forced RAW

The short 40 MHz low-entropy run avoided internal overwrite:

- `direct_overwrite_risk_count=0`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`

So the all-RAW result is not caused by the direct internal payload being overwritten before encode.

## Raw Payload Inspection

One short `density-lowclk` PRLE block was read back via real USB stream:

`capture/density_bitscrambler_3b5d7cbd_20260618/low_pair_neg_target64640.prle`

The first group-raw payload begins:

`f0 23 cc 55 aa 00 0f f0 33 cc 55 aa 00 ff 0f 77 ...`

The expected low-density pair-byte sequence should be a stable 8-group rotation of:

`00 ff 0f f0 33 cc 55 aa`

PC-side model matching across all 1024 sample start offsets and several lane maps found only about 5% byte match. This means the captured live payload is not just a small pair-order permutation of the expected density generator output.

## Current Conclusion

The requested BitScrambler lane mapping has been restored to `3b5d7cbd...` and verified. The remaining all-RAW behavior is not explained by that file.

The next likely causes are:

1. PARLIO TX density payload bit/word ordering does not match the model used by the PRLE validator.
2. The live PARLIO TX -> wire -> PARLIO RX -> BitScrambler path is producing a different raw group layout than the synthetic PRLE benchmark input.
3. The direct PRLE raw-pair remap helper `hbprobe_la_prle_direct_raw_pair()` may be stale for the current product profile, but the poor payload match suggests this is larger than a one-pair rotation.
4. The density waveform generator needs a direct raw readback/channel-order calibration path before using entropy/RLE counters as the validation signal.

## Recommended Next Step

Add a narrow diagnostic mode that captures one short direct-internal raw block and reports per-pair first bytes plus transition counts before entropy selection. Use it to compare:

- expected density generator pair bytes,
- raw BitScrambler output pair bytes,
- `hbprobe_la_prle_direct_raw_pair()` remapped pair bytes.

This should identify whether the mismatch is TX packing, RX lane mapping, BitScrambler output layout, or the PRLE raw-pair remap.
