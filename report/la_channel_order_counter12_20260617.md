# LA channel order and counter12 validation - 2026-06-17

## Base

- Started from local commit `60b421d` (`la: read direct raw buffer by captured segments`).
- Goal: fix LA channel ordering after the direct raw readback gap fix, then validate the 12-bit counter capture path.

## Files changed

- `code/hbprobe/main/la_rx_chmajor_4s_16ch.bsasm`
  - Replaced the old "raw lanes rotated by two" mapping.
  - New mapping is physical channel order with only the measured LA2/LA3 raw-lane swap corrected.
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`
  - Fixed the macOS-only flash workflow:
    - if app is alive, first send the HBProbe vendor `boot-rom` command;
    - flash from ROM with `esptool --before no-reset --after no-reset write-flash @flash_args`;
    - tolerate the post-write force-download register read failing when the target has already left ROM.

## Build and flash

- `idf.py build`: pass.
- Flash used the fixed workflow manually:
  - vendor `boot-rom`;
  - direct `esptool --before no-reset --after no-reset write-flash @flash_args`;
  - clear `LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT` bit and poll app.
- App returned and `la-status` worked after flash.

## Channel mapping before fix

Static one-hot and PWM checks showed the previous BitScrambler mapping was wrong for this board:

| Source GPIO | Expected LA | Observed logical channel before fix |
| --- | ---: | ---: |
| GPIO26 | LA0 | ch2 |
| GPIO27 | LA1 | ch3 |
| GPIO28 | LA2 | ch5 |
| GPIO29 | LA3 | ch4 |
| GPIO31 | LA5 | ch7 |
| GPIO32 | LA6 | ch8 |
| GPIO33 | LA7 | ch9 |
| GPIO20 | LA8 | ch10 |
| GPIO21 | LA9 | ch11 |
| GPIO22 | LA10 | ch12 |
| GPIO6 | LA11 | ch13 |

This means the old "LA0/1 are raw lanes 14/15" assumption was not valid for the current wiring/board.

## Channel mapping after fix

Static one-hot tests after flashing the new bsasm:

| Source GPIO | Expected LA | Observed logical channel after fix |
| --- | ---: | ---: |
| GPIO26 | LA0 | ch0 |
| GPIO27 | LA1 | ch1 |
| GPIO28 | LA2 | ch2 |
| GPIO29 | LA3 | ch3 |
| GPIO30 | LA4 | ch4 when GPIO43 is self-driven; external GPIO30 path is unstable |
| GPIO31 | LA5 | ch5 |
| GPIO32 | LA6 | ch6 |
| GPIO33 | LA7 | ch7 |
| GPIO20 | LA8 | ch8 |
| GPIO21 | LA9 | ch9 |
| GPIO22 | LA10 | ch10 |
| GPIO6 | LA11 | ch11 |

PWM dynamic validation:

| Source | Expected | Observed |
| --- | ---: | ---: |
| GPIO26 -> GPIO39 | ch0 20 MHz | ch0 20.000 MHz |
| GPIO27 -> GPIO40 | ch1 10 MHz | ch1 10.000 MHz |
| GPIO28 -> GPIO41 | ch2 5 MHz | ch2 5.000 MHz |
| GPIO29 -> GPIO42 | ch3 2.5 MHz | ch3 2.500 MHz |

Artifacts:

- `capture/la_channel_order_20260617/pwm_after_40msps.sr`
- `capture/la_channel_order_20260617/static_onehot_after/mapping.json`

## 12-bit counter result

Command:

```bash
skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  --timeout-ms 10000 counter12-capture \
  --rx-bytes 32768 \
  --prefix task3_channel_order_fixed
```

Result:

- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `raw_mem_descriptor_wrap_count=0`
- callback-window rate: `77.283 MB/s`
- analyzer:
  - `long_run_count=0`
  - `run_min/avg/max=20/39.998/40`
  - `transition_error_count=822`

The remaining transition errors are concentrated on bit4 and carry bits:

- bit4 mismatch count: `822`
- next affected bits are carry-dependent: bit5 `411`, bit6 `206`, bit7 `103`, etc.
- Example sequence: `0x5af -> 0x5a0`, expected `0x5b0`.

This means the capture is continuous, but counter bit4 is not reaching LA4 reliably.

## LA4 diagnosis

- GPIO43/PARLIO lane4 is valid:
  - driving GPIO43 itself high before capture produced logical ch4 high for all samples.
- The unstable path is external/test-source side:
  - GPIO30 -> GPIO43 capture is not stable in raw-buffer capture;
  - counter12 bit4, which uses GPIO30, is effectively missing during the PARLIO TX counter run.

Conclusion: the software channel order is fixed. The remaining 12-bit counter failure is blocked on the GPIO30 -> GPIO43 / LA4 loopback link or GPIO30 test-source behavior, not on BitScrambler channel order.

## 5 MHz normal streaming regression

- First 0.5 s run still showed the known intermittent queue pressure:
  - `rx_overflow=3`
  - `comp_overflow=6`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=8`
  - `comp_ring_high_watermark=32`
- Immediate retry passed:
  - `rx_overflow=0`
  - `comp_overflow=0`
  - `usb_overflow=0`
  - `raw_ring_high_watermark=4`
  - `comp_ring_high_watermark=9`

This intermittent 5 MHz streaming pressure predates this channel-order patch and remains a separate pipeline scheduling/queue item.

## Remaining work

1. Re-test or rewire GPIO30 -> GPIO43 so LA4 can be validated with the 12-bit counter.
2. Re-run `counter12-capture`; expected pass criteria are `transition_error_count=0` and `long_run_count=0`.
3. Continue the product-path LA work:
   - keep 2ch-pair u64 RLE as the current production compression baseline;
   - continue entropy mode completion;
   - investigate the intermittent 5 MHz streaming raw/comp ring pressure separately.
