# LA BitScrambler Lane Order Fix

Date: 2026-06-19

## Goal

After the second ESP32-P4 PARLIO TX testbench was connected, HBProbe LA direct raw-buffer captures showed:

- GPIO28 -> GPIO41 and GPIO29 -> GPIO42 were physically connected correctly
- GPIO15 -> GPIO54 had been disconnected and was repaired
- captured `counter16`/`gray16` still showed LA2/LA3 swapped before this patch

The goal was to determine whether the remaining LA2/LA3 issue was BitScrambler/software mapping, then fix and validate it.

## Root Cause

`code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm` contained an old hard-coded LA2/LA3 swap:

```text
output ch2 <= input bit3
output ch3 <= input bit2
```

The comment said it normalized an older observed raw-lane swap. With the current two-board wiring confirmed correct, that compensation was wrong and caused downstream RAW/PRLE frames to expose LA2 and LA3 swapped.

LA14 was a separate physical issue: TX GPIO15 -> HB LA GPIO54 was not connected. The user fixed that wiring before the final validation.

## Code Change

Changed `la_rx_chmajor_4s_16ch.bsasm` to keep physical lane order:

```text
output ch2 <= input bit2
output ch3 <= input bit3
```

The BitScrambler program is now a pure 16-bit sample-major to 4-sample channel-block-major transform. Board/profile-specific lane remapping should not be hidden in this transform.

## Build And Flash

Build command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: passed.

Build regenerated the BitScrambler binary:

```text
Generating la_rx_chmajor_4s_16ch.bsbin
Written 3 instructions and 0 32-bit words of LUT.
```

Flash command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py --timeout-ms 10000 flash-current
```

Result: firmware write succeeded. The script's final reset-to-app cleanup failed because the temporary ROM port disappeared, but the HBProbe app re-enumerated normally afterward:

```text
0d28:0205 HB Probe Basic
```

## Validation Setup

Second P4 TX board:

```text
/dev/cu.usbmodem11401
```

HBProbe LA:

- direct PSRAM raw-buffer capture
- external RX clock on GPIO16
- negative sample edge
- 16-bit data width
- 16x4 BitScrambler raw layout

## Results

### Counter16 20 MHz

TX command:

```text
counter16 20000000
```

Capture files:

```text
capture/hb_extp4_counter16_20m_bsfix_20260619_135949.raw
capture/hb_extp4_counter16_20m_bsfix_20260619_135949.sr
capture/hb_extp4_counter16_20m_bsfix_20260619_135949.dsl
```

Result:

```text
checked_samples=133019
bad_count=4
transition_mask=0xffff
missing_required_transition_mask=0x0000
```

Before the fix, counter preview showed the characteristic LA2/LA3 swap:

```text
... 0x0880 0x0881 0x0882 0x0883 0x0888 0x0889 ...
```

After the fix, preview is ordered:

```text
0xc080 0xc081 0xc082 0xc083 0xc084 0xc085 0xc086 0xc087
```

The remaining few counter errors are startup/boundary artifacts; all 16 bits transition and LA14 is no longer stuck low.

### Gray16 20 MHz

TX command:

```text
gray16 20000000
```

Negative-edge capture:

```text
capture/hb_extp4_gray16_20m_bsfix_neg_20260619_140007.raw
capture/hb_extp4_gray16_20m_bsfix_neg_20260619_140007.sr
capture/hb_extp4_gray16_20m_bsfix_neg_20260619_140007.dsl
```

Positive-edge capture:

```text
capture/hb_extp4_gray16_20m_bsfix_pos_20260619_140008.raw
capture/hb_extp4_gray16_20m_bsfix_pos_20260619_140008.sr
capture/hb_extp4_gray16_20m_bsfix_pos_20260619_140008.dsl
```

Negative edge results:

| discarded startup samples | checked | bad | gray_hamming_bad | transition_mask | result |
| ---: | ---: | ---: | ---: | ---: | --- |
| 64 | 133019 | 2 | 1 | 0xffff | startup errors only |
| 256 | 132827 | 0 | 0 | 0xffff | pass |
| 512 | 132571 | 0 | 0 | 0xffff | pass |
| 1024 | 132059 | 0 | 0 | 0xffff | pass |

Positive edge still fails after discard:

```text
discard=512 checked=132571 bad=3752 gray_hamming_bad=3752
```

Conclusion: external-clock capture should use negative edge for this TX/RX wiring.

### Gray16 40 MHz

TX command:

```text
gray16 40000000
```

Capture files:

```text
capture/hb_extp4_gray16_40m_bsfix_neg_20260619_140030.raw
capture/hb_extp4_gray16_40m_bsfix_neg_20260619_140030.sr
capture/hb_extp4_gray16_40m_bsfix_neg_20260619_140030.dsl
```

Result:

| discarded startup samples | checked | bad | gray_hamming_bad | transition_mask | result |
| ---: | ---: | ---: | ---: | ---: | --- |
| 256 | 263899 | 0 | 0 | 0xffff | pass |
| 512 | 263643 | 0 | 0 | 0xffff | pass |
| 1024 | 263131 | 0 | 0 | 0xffff | pass |
| 2048 | 262107 | 0 | 0 | 0xffff | pass |

This confirms the fixed BitScrambler lane mapping works at 40 MHz external sample clock for the deterministic Gray16 source.

## Current TX Board State

After testing, the second P4 TX board was restored to:

```text
gray16 20000000
```

## Conclusion

The remaining LA2/LA3 issue was software-side BitScrambler lane remapping, not the GPIO28/GPIO29 wiring. The old hard-coded swap has been removed.

After the user repaired GPIO15 -> GPIO54, LA14 participates correctly and all 16 channels transition. `gray16 40000000` with external negative-edge sampling passes after discarding startup samples.

## Next Step

Use this corrected lane mapping for the PRLE product path and rerun product-level mixed RAW/RLE captures with the two-board source. The validation scripts should discard a small startup window for external source-clocked captures before judging continuity.
