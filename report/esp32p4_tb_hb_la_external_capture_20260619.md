# ESP32-P4 TX Testbench HB LA External Capture

Date: 2026-06-19

## Goal

DSLogic is unavailable because its USB cable is currently used by the second ESP32-P4 testbench board. Validate the second P4 PARLIO TX output with HBProbe LA itself.

## Setup

TX board serial port:

```text
/dev/cu.usbmodem11401
```

TX board command used for the main capture:

```text
gray16 20000000
```

HBProbe LA capture path:

- direct PSRAM raw-buffer capture
- external RX clock
- RX clock GPIO: GPIO16
- sample edge: negative edge
- data width: 16
- raw layout: 16x4

Expected clock/data wiring:

| TX GPIO | HB LA GPIO | LA Channel |
| ---: | ---: | ---: |
| 26 | 39 | LA0 |
| 27 | 40 | LA1 |
| 28 | 41 | LA2 |
| 29 | 42 | LA3 |
| 30 | 43 | LA4 |
| 31 | 44 | LA5 |
| 32 | 45 | LA6 |
| 33 | 46 | LA7 |
| 20 | 47 | LA8 |
| 21 | 48 | LA9 |
| 22 | 49 | LA10 |
| 6 | 50 | LA11 |
| 13 | 52 | LA12 |
| 14 | 53 | LA13 |
| 15 | 54 | LA14 |
| 12 | 11 | LA15 |
| 17 | 16 | external RX clock |

## Capture Files

Main Gray16 capture:

```text
capture/hb_extp4_gray16_20m_20260619_132231.raw
capture/hb_extp4_gray16_20m_20260619_132231.sr
capture/hb_extp4_gray16_20m_20260619_132231.dsl
```

Positive/negative edge comparison:

```text
capture/hb_extp4_gray16_20m_pos_20260619_132258.sr
capture/hb_extp4_gray16_20m_pos_20260619_132258.dsl
capture/hb_extp4_gray16_20m_neg_20260619_132300.sr
capture/hb_extp4_gray16_20m_neg_20260619_132300.dsl
```

Counter16 diagnostic:

```text
capture/hb_extp4_counter16_20m_neg_20260619_132331.raw
capture/hb_extp4_counter16_20m_neg_20260619_132331.sr
capture/hb_extp4_counter16_20m_neg_20260619_132331.dsl
```

Walking16 diagnostic:

```text
capture/hb_extp4_walking16_1m_neg_20260619_132608.raw
capture/hb_extp4_walking16_1m_neg_20260619_132608.sr
capture/hb_extp4_walking16_1m_neg_20260619_132608.dsl
```

## Raw Capture Health

The main 20 MHz external-clock raw-buffer capture completed as a valid bounded burst:

```text
result_class=bounded_complete
sample_rate_hz=20000000
theoretical=40000000 B/s
callback_window=39540291 B/s
rx_overflow=0
edata_out_of_range=0
descriptor_wrap_count=0
capture_done=1
readback_safe=1
```

This confirms the HBProbe front-end can receive from the second P4 testbench through GPIO16 external clock in this configuration. The issue below is channel correctness, not raw-buffer throughput.

## Gray16 Result

Gray16 validation failed:

```text
checked_samples=526235
bad_count=321396
gray_hamming_bad_count=40
transition_mask=0xbfff
missing_required_transition_mask=0x4000
```

Positive and negative edge comparison both failed. Negative edge is still better:

| edge | checked | bad | gray_hamming_bad | transition_mask | missing |
| --- | ---: | ---: | ---: | ---: | ---: |
| pos | 133019 | 84075 | 7175 | 0xbfff | 0x4000 |
| neg | 133019 | 81772 | 27 | 0xbfff | 0x4000 |

## Counter16 Diagnostic

Counter16 preview:

```text
0x0880 0x0881 0x0882 0x0883 0x0888 0x0889 0x088a 0x088b
0x0884 0x0885 0x0886 0x0887 0x088c 0x088d 0x088e 0x088f
```

This is the expected binary counter sequence if bit 2 and bit 3 are swapped.

Transition counts from the first 200k samples:

```text
bit0=133082 bit1=66541 bit2=16635 bit3=33271
bit4=8318 bit5=4159 bit6=2080 bit7=1039
bit8=522 bit9=260 bit10=130 bit11=65
bit12=34 bit13=18 bit14=0 bit15=5
```

Interpretation:

- LA2 and LA3 are swapped relative to the expected channel order.
- LA14 is stuck low in this capture.
- LA15 has transitions.

Applying an offline LA2/LA3 bit swap reduces counter validation errors from 24952 to 11, so the low/mid channel order issue is dominated by the LA2/LA3 swap. The remaining errors are consistent with LA14 not being captured.

## Walking16 Diagnostic

The TX testbench now includes a `walking16 <freq_hz>` command. The first implementation used a 32-byte payload and failed because `esp_cache_msync()` requires cache-line-aligned length. It was fixed to a 64-byte payload: 32 samples, two repeated 16-sample one-hot cycles.

Observed stable one-hot sequence includes:

```text
0x0002 0x0008 0x0004 0x0010 0x0020 0x0040 0x0080 0x0100
0x0200 0x0400 0x0800 0x1000 0x2000 0x0000 0x8000
```

This independently confirms:

- observed `0x0008` and `0x0004` are reversed around the expected bit2/bit3 positions
- the position where `0x4000` should appear is read as `0x0000`
- `0x8000` is present

## Current State

After diagnostics, the TX board was restored to:

```text
gray16 20000000
```

Status:

```text
pattern=gray16
frequency_hz=20000000
payload_bytes=131072
last_error=0
```

## Conclusion

HBProbe LA can capture the second P4's external-clock stream with no raw-buffer overflow. The immediate blocker for 16-channel Gray/counter validation is channel correctness:

1. LA2/LA3 are swapped relative to expected logical order.
2. LA14 currently reads as stuck low.

The next step is to fix the channel mapping or physical wiring before using this two-board source for PRLE product-path validation.

Recommended checks:

1. Verify TX GPIO28 -> HB LA GPIO41 and TX GPIO29 -> HB LA GPIO42 are not crossed.
2. Verify TX GPIO15 -> HB LA GPIO54 for LA14.
3. If wiring is confirmed correct, inspect HBProbe BitScrambler lane mapping for LA2/LA3 and LA14.
4. Re-run `walking16 1000000` after the mapping fix; the stable sequence should contain one-hot bits in strict LA0..LA15 order.
