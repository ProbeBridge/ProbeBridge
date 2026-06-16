# LA source-clocked counter/gray validation

Date: 2026-06-17

Base commit: `a504b05 la: add walking16 loopback verification`

## Goal

Validate raw-buffer LA capture with a source-synchronous clock. The test uses a
PARLIO TX-generated counter/gray source, routes its TX clock back to the PARLIO
RX external clock input, and also samples that clock on D15 for DSView
inspection.

Current wiring:

- GPIO17 -> GPIO16: PARLIO TX clock to PARLIO RX external clock
- GPIO17 -> GPIO11 / LA15: sampled clock monitor on D15
- GPIO26..33 -> GPIO39..46: D0..D7
- GPIO20 -> GPIO47: D8
- GPIO21 -> GPIO48: D9
- GPIO22 -> GPIO49: D10
- GPIO6 -> GPIO50: D11
- GPIO13 -> GPIO52: D12
- GPIO14 -> GPIO53: D13
- GPIO15 -> GPIO54: D14
- GPIO12 is not driven in `*clk` modes

## Files changed

- `code/hbprobe/main/hbprobe_usb.h`
- `code/hbprobe/main/main.c`
- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## Implementation

Added vendor command `HBPROBE_REQ_LA_RAW_MEM_SET_CLOCK` (`0x68`) for raw-memory
capture clock selection:

- `internal`: existing behavior, internal PARLIO RX clock output
- `external`: `PARLIO_CLK_SRC_EXTERNAL`, default RX clock input GPIO16
- external sample edge is selectable; current workflow uses negative edge

Normal LA streaming still uses internal clock, `partial_rx_en=true`, and
`indirect_mount=true`.

Added hardware pattern modes:

- `counter16`, `gray16`
- `counter15clk`, `gray15clk`
- `counter14clk`, `gray14clk`

The `*clk` modes use PARLIO TX `data_width=16` because the driver requires a
power-of-two width, but D15 is left unconnected in the TX data GPIO map. GPIO17
is the TX clock output and is used as both the RX clock input and the sampled
D15 clock monitor.

For high-speed source validation:

- `gray15clk` uses a 64KB PSRAM DMA payload.
- `gray14clk` uses a 32KB internal DMA payload.
- Dynamic payloads are cache-synced before PARLIO TX DMA.

Added macOS workflow command:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  counter16-clocked-capture --pattern gray14clk --clock-hz 20000000,40000000
```

The workflow starts the pattern, captures through direct PSRAM raw-buffer mode
with external RX clock, writes `.sr`, converts to `.dsl`, and validates the
counter/gray sequence.

## Results

Sequence validation ignores the first 2048 samples and last 1024 samples.

| Pattern | Clock | Payload RAM | Samples checked | Sequence errors | Result |
| --- | ---: | --- | ---: | ---: | --- |
| `gray15clk` | 5 MHz | PSRAM DMA | 523228 | 0 | PASS |
| `gray15clk` | 10 MHz | PSRAM DMA | 523228 | 0 | PASS |
| `gray15clk` | 20 MHz | PSRAM DMA | 523228 | 65403 | FAIL |
| `gray15clk` | 40 MHz | PSRAM DMA | 523228 | 65404 | FAIL |
| `gray14clk` | 20 MHz | internal DMA | 523228 | 0 | PASS |
| `gray14clk` | 40 MHz | internal DMA | 523228 | 0 | PASS |

The 15-bit failures show an 8-sample repeating/backward pattern while LA status
still reports no RX overflow, no `edata` out-of-range events, and no descriptor
wrap errors. This points to the PARLIO TX test source path reading the large
PSRAM waveform payload unreliably above 10MHz, not to the raw-buffer RX path.

The 14-bit internal-RAM source avoids that source limitation and validates the
source-clocked raw-buffer capture path at 40MHz. The 40MHz run observed about
75.9MB/s in the raw-memory callback window, close to the previously measured
direct-PSRAM raw-buffer rate for this path.

Output files for the passing 14-bit run:

- `capture/la_counter16_clocked_20260617/gray14clk_ext_pass_20mhz_20msps.sr`
- `capture/la_counter16_clocked_20260617/gray14clk_ext_pass_20mhz_20msps.dsl`
- `capture/la_counter16_clocked_20260617/gray14clk_ext_pass_20mhz_analysis.json`
- `capture/la_counter16_clocked_20260617/gray14clk_ext_pass_40mhz_40msps.sr`
- `capture/la_counter16_clocked_20260617/gray14clk_ext_pass_40mhz_40msps.dsl`
- `capture/la_counter16_clocked_20260617/gray14clk_ext_pass_40mhz_analysis.json`

## Regression

Normal 5MHz LA streaming still uses the internal RX clock path. A 0.3s run
completed cleanly:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- `raw_ring_high_watermark=3`
- `comp_ring_high_watermark=29`
- `raw_direct_pack_avg_us=66`
- `raw_direct_pack_max_us=183`

## Conclusion

The direct raw-buffer path can capture a 40MHz source-clocked gray sequence when
the test source payload is in internal DMA RAM. For the current robustness work,
`gray14clk` is the reliable high-speed self-test mode.

`gray15clk`/`gray16` still need a better high-speed pattern source before they
can be used as proof of 15/16-bit source-clocked capture. The next likely work
is either a compact counter source that does not stream a full-period PSRAM
payload, or a TX-side investigation of high-speed PSRAM DMA payload reads.
