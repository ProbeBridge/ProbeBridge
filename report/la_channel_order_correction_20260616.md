# LA Channel Order Correction - 2026-06-16

## Scope

Fix and verify the LA channel order for the current wiring:

```text
GPIO26..34 -> GPIO39..47
GPIO36..38 -> GPIO48..50
```

The user-observed DSView PWM result before this patch was:

```text
D0  = 5MHz
D1  = 2.5MHz
D14 = 20MHz
D15 = 10MHz
```

This showed that the final 16ch PRLE/SR/DSL output was rotated by two channels.

## Change

Changed:

```text
code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm
```

The 16ch BitScrambler program now normalizes the observed ESP32-P4
PARLIO/BitScrambler raw lane rotation:

```text
output CHn reads raw lane ((n + 14) & 15)
```

This keeps the external/product channel order intuitive:

```text
LA GPIO39..54 -> HB LA CH0..15 -> SR/DSL D0..D15
```

No host frame format, PRLE block format, USB endpoint policy, or RLE policy was
changed.

## Build And Flash

Build command:

```text
source /Users/franklong/esp/esp-idf/export.sh >/dev/null
idf.py -C code/hbprobe build
```

Result: PASS.

Flash command:

```text
idf.py -C code/hbprobe -p /dev/cu.usbmodem11301 flash
```

Result: PASS.

## PRLE PWM Verification

Generated:

```text
capture/la_channel_order_20260616/hbprobe_prle_40m_pwm_remap.sr
capture/la_channel_order_20260616/hbprobe_prle_40m_pwm_remap.dsl
```

`sigrok-cli -i ... --show` confirms:

```text
Samplerate: 40000000
Channels: 16
Logic unitsize: 2
Logic sample count: 2097152
```

Stable-region frequency check:

| Channel | Measured rate | Expected source |
| --- | ---: | --- |
| D0 | 19.936MHz | GPIO26 / 20MHz |
| D1 | 9.968MHz | GPIO27 / 10MHz |
| D2 | 5.048MHz | GPIO28 / 5MHz |
| D3 | 2.524MHz | GPIO29 / 2.5MHz |

## One-Hot Channel Mapping

Final PRLE/SR path one-hot result:

| Source GPIO | Wired LA GPIO | Observed channel |
| --- | --- | --- |
| GPIO26 | GPIO39 | D0 |
| GPIO27 | GPIO40 | D1 |
| GPIO28 | GPIO41 | D2 |
| GPIO29 | GPIO42 | D3 |
| GPIO30 | GPIO43 | D4 |
| GPIO31 | GPIO44 | D5 |
| GPIO32 | GPIO45 | D6 |
| GPIO33 | GPIO46 | D7 |
| GPIO34 | GPIO47 | D8 |
| GPIO36 | GPIO48 | D9 |
| GPIO37 | GPIO49 | D10 |
| GPIO38 | GPIO50 | D11 |

GPIO36 first failed in a batch run but passed on a dedicated retry. A separate
GPIO loopback read also passed:

```text
GPIO36->GPIO48 low_read=0 high_read=1
```

## Startup Blank Windows

The user-observed startup blank windows are still present after channel-order
correction, so they are not caused by channel numbering.

In the corrected PWM capture, D0..D3 are all zero in these startup spans:

| Start sample | End sample | Duration |
| ---: | ---: | ---: |
| 16380 | 18144 | 44.1us |
| 34528 | 36288 | 44.0us |
| 52672 | 54432 | 44.0us |
| 70816 | 72576 | 44.0us |
| 88960 | 90720 | 44.0us |

This should be handled as a separate PRLE/direct-capture startup issue. The
likely area is capture/pattern start ordering or direct-internal-pair block
startup ownership, not SR-to-DSL conversion and not channel remapping.

## Notes

`la-debug-reorder` produced inconsistent one-hot results after this change and
was not used as the final channel-order proof. The PRLE-to-SR path is the
product path used by the DSView files, so the table above is based on PRLE/SR
output.

## Next Work

1. Fix PRLE startup blank windows.
2. Update or deprecate `la-debug-reorder` so it matches the corrected 16ch
   BitScrambler channel semantics.
3. Add a direct 12/16-channel mapping diagnostic command to avoid repeated
   per-pin capture scripts.
