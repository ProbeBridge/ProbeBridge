# LA Density Pattern PRLE Test - 2026-06-17

## Base

- Started from latest local LA state after mixed PRLE internal/external clock testing.
- Firmware build passed with ESP-IDF 6.2.
- App binary size: `0x84a10`, app partition free: `0x7b5f0`.

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Change Summary

Added three deterministic hardware pattern modes for LA PRLE tests:

- `density-lowclk`
- `density-mixedclk`
- `density-highclk`

These modes use PARLIO TX and a compact 1024-sample / 2048-byte repeating payload instead of relying on large counter/gray-code payloads. D15/GPIO12 is not data-driven in these modes, so D15/GPIO11 can remain connected to GPIO17 as source-clock monitor or later trigger input.

The host command `la-hw-pattern-start --hw-kind density-* --base-hz <Hz>` now correctly uses `--base-hz` for density modes.

## Test Setup

Data wiring remained:

- GPIO26..33 -> LA0..LA7 / GPIO39..46
- GPIO20 -> LA8 / GPIO47
- GPIO21 -> LA9 / GPIO48
- GPIO22 -> LA10 / GPIO49
- GPIO6 -> LA11 / GPIO50
- GPIO13 -> LA12 / GPIO52
- GPIO14 -> LA13 / GPIO53
- GPIO15 -> LA14 / GPIO54
- GPIO17 -> GPIO16 external RX clock
- GPIO17 -> LA15/GPIO11 clock monitor

PRLE path under test:

`PARLIO RX -> BitScrambler -> internal DMA blocks -> 2ch-pair u64 PRLE -> PSRAM fixed blocks -> LA EP85/EP86`

Common PRLE settings:

- mode: `direct-internal-pair`
- active channels: 16
- target raw bytes: 8,388,608
- direct payload: 196,608 bytes = 6 x 32KB blocks
- USB stream: 2 EP IN
- stream block size: 65,024 bytes

## Results

| Pattern | Clock | PSRAM ring | raw encoded | payload bytes | USB block bytes | RLE records | RAW records | payload ratio | USB-block ratio | overflow |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| density-lowclk | 10MHz internal | 8MB | 8,388,608 | 57,344 | 65,024 | 100.0% | 0.0% | 146.29:1 | 129.01:1 | none |
| density-mixedclk | 10MHz internal | 8MB | 8,388,608 | 3,641,793 | 4,161,536 | 62.5% | 37.5% | 2.30:1 | 2.02:1 | none |
| density-mixedclk | 10MHz external | 8MB | 8,388,608 | 3,592,296 | 4,161,536 | 62.5% | 37.5% | 2.34:1 | 2.02:1 | none |
| density-highclk | 10MHz internal | 16MB | 8,388,608 | 8,425,472 | 16,646,144 | 0.0% | 100.0% | 1.00:1 | 0.50:1 | none |
| density-lowclk | 40MHz external | 8MB | 8,388,608 | 882,768 | 975,360 | 100.0% | 0.0% | 9.50:1 | 8.60:1 | none |
| density-mixedclk | 20MHz external | 8MB | 8,388,608 | 4,295,820 | 5,592,064 | 62.5% | 37.5% | 1.95:1 | 1.50:1 | none |
| density-mixedclk | 40MHz external | 16MB | 5,439,488 | 3,067,212 | 3,641,344 | 62.5% | 37.5% | 1.77:1 | 1.49:1 | raw overflow |

Notes:

- `density-highclk` with an 8MB PSRAM ring overflowed because high-entropy RAW frames are about 32,912 bytes, while the current 65,024-byte USB block can hold only one such frame. That wastes about half of each fixed block as padding. Re-running with a 16MB PSRAM ring removed the overflow.
- `density-mixedclk` at 40MHz still overflows the 6-block direct internal queue. The front-end observed about 74MB/s, but encode/PSRAM block cadence cannot keep up for this mixed high-entropy case.
- `density-lowclk` at 40MHz external passed with no overflow; this confirms the compact deterministic pattern generator is usable for high-rate low-entropy PRLE validation.

## 5MHz Streaming Regression

Command:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture --sample-rate 5000000 --seconds 0.2 --timeout-ms 10000 --quiet
```

Result:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3/8`
- `comp_ring_high_watermark=32/32`
- `raw_direct_pack_avg/max=66/148us`

The run was clean, but the comp queue did reach high watermark. This remains a queue-pressure item to watch in longer streaming tests.

## Output Artifacts

Test logs and PRLE block captures are under:

`capture/la_prle_density_patterns_20260617/`

They are not committed because they are generated hardware captures.

## Conclusions

- The new density modes replace large counter/gray-code waveform payloads for deterministic PRLE stress tests.
- Low, mixed, and high entropy cases are now reproducible from a compact 2KB PARLIO TX payload.
- 10MHz internal/external mixed PRLE is clean.
- 20MHz external mixed PRLE is clean.
- 40MHz low-entropy PRLE is clean.
- 40MHz mixed entropy still needs product-path optimization: more direct internal blocks/static DMA RAM, better high-entropy raw-buffer selection, and/or a fixed-block geometry that reduces RAW-frame padding.

## Next Work

- Keep `2ch-pair u64 PRLE` as the current product encoder baseline.
- Add D15 trigger-input tests as already listed in `report/todo.md`.
- Optimize high-entropy handling so RAW frames do not waste half of each 65,024-byte USB block.
- Retest 40MHz mixed entropy after increasing direct internal block capacity or adding early entropy routing to raw-buffer mode.
