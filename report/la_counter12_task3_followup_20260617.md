# LA Counter12 Task3 Follow-up - 2026-06-17

Base commit: `e877790 tools: gate protocol counter validation`

## Scope

This follow-up continues Task3: 12-bit counter sampling validation. It does not change firmware, PRLE, USB, BitScrambler, LA protocol, or capture behavior.

Changed file:

- `skill/la_counter_gap_analyze.py`

Change:

- Add per-channel statistics to counter analysis output and JSON:
  - `edge_count`
  - `high_count`
  - `high_pct`
  - first/last level

This makes counter failures directly identify suspicious channels instead of only reporting state transition errors.

## Latest Counter12 Run

Command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py counter12-capture
```

Capture path was safe:

- `rx_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `raw_mem_descriptor_wrap_count=0`
- `raw_mem_buffer_overflow=0`
- `readback_safe=1`
- `capture_done=1`

But counter validation failed:

- samples: `526300`
- runs: `14075`
- expected run: `40` samples at 40 MS/s with 1 MHz counter step
- run min/avg/max: `1 / 37.393 / 160`
- transition errors: `1537`
- long runs: `4`
- short runs: `0`

## Channel Evidence

Expected edge counts are approximate because the capture length is finite, but the ratios should follow a binary counter.

| Bit / LA channel | Observed edges | High % | Expected pattern |
| --- | ---: | ---: | --- |
| D0 / LA0 | 13391 | 50.002% | close to bit0 |
| D1 / LA1 | 6883 | 49.991% | close to bit1 |
| D2 / LA2 | 3473 | 49.930% | close to bit2 |
| D3 / LA3 | 1767 | 50.025% | close to bit3 |
| D4 / LA4 | 24 | 0.086% | bad; bit4 should be about 822 edges |
| D5 / LA5 | 535 | 49.997% | active but edge count not ideal |
| D6 / LA6 | 455 | 50.032% | active but edge count not ideal |
| D7 / LA7 | 226 | 49.614% | active |
| D8 / LA8 | 116 | 49.708% | active |
| D9 / LA9 | 55 | 49.554% | active |
| D10 / LA10 | 29 | 53.147% | active |
| D11 / LA11 | 319 | 53.214% | suspicious; much higher than expected for bit11 |

The primary blocker remains D4. LA11 also needs a closer look after D4 is fixed because its edge count is too high for bit11.

## Static Loopback Rescan

Current configured wiring:

- GPIO26..33 -> LA0..LA7 / GPIO39..46
- GPIO20 -> LA8 / GPIO47
- GPIO21 -> LA9 / GPIO48
- GPIO22 -> LA10 / GPIO49
- GPIO6 -> LA11 / GPIO50

Static `gpio-loopback-read` result:

| Bit | Source -> LA GPIO | Result |
| --- | --- | --- |
| D0 | GPIO26 -> GPIO39 | pass |
| D1 | GPIO27 -> GPIO40 | pass |
| D2 | GPIO28 -> GPIO41 | fail low/high `0/0` |
| D3 | GPIO29 -> GPIO42 | fail low/high `0/0` |
| D4 | GPIO30 -> GPIO43 | fail low/high `1/1` |
| D5 | GPIO31 -> GPIO44 | pass |
| D6 | GPIO32 -> GPIO45 | pass |
| D7 | GPIO33 -> GPIO46 | pass |
| D8 | GPIO20 -> GPIO47 | pass |
| D9 | GPIO21 -> GPIO48 | pass |
| D10 | GPIO22 -> GPIO49 | pass |
| D11 | GPIO6 -> GPIO50 | pass |

D2/D3 fail in static GPIO loopback but show plausible dynamic edge counts in the captured counter stream, so they are lower priority than D4. D4 fails both static and dynamic evidence.

## Conclusion

Task3 is not passed yet. The LA raw-buffer capture path itself is safe, but the 12-bit counter validation is blocked by the physical/output path, primarily:

1. GPIO30 -> GPIO43 / LA4 is not transmitting the counter bit.
2. GPIO6 -> GPIO50 / LA11 is static-loopback OK but dynamic edge count is suspicious and should be rechecked after D4 is fixed.

No firmware hot-path change is justified until the physical counter loopback can produce all 12 expected bit streams.

