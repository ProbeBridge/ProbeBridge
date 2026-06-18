# LA PRLE Force-RLE Validation Switch

Date: 2026-06-19
Base commit: `3d90a1e la: centralize session start cleanup`

## Goal

Add a benchmark-only switch that bypasses PRLE entropy raw-force so the live
capture path can be forced to attempt pair-u64 RLE. This is for validation only.
The default product behavior remains entropy-guided:

- high entropy: group RAW / direct raw-buffer path
- low entropy: PRLE RLE when useful

## Files Changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/hbprobe/tools/hbprobe_bulk.py`

## Implementation

Firmware:

- Added internal PRLE bench flag `requested_force_rle_validation`.
- Added PRLE bench config selector `7`.
- When this flag is set:
  - per-pair entropy precheck returns "not raw forced"
  - all-pair entropy force mask is forced to zero
  - encoder still falls back to RAW if RLE aborts or is not smaller
- Full LA soft reset clears the validation flag.
- No PRLE status struct or host unpack format change was made.

Host:

- Added `--prle-force-rle` to `la-parlio-rle-psram-bench`.
- `la-parlio-rle-psram-bench` always writes selector 7, either 0 or 1, so a
  previous forced run cannot leak into the next run.
- `la_prle_entropy_probe()` explicitly writes selector 7 as 0.
- `la-capture-auto` explicitly clears `prle_force_rle` before invoking the PRLE
  product path, so product auto mode cannot be changed by this benchmark option.

## Build And Flash

- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
  passed.
- `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current`
  passed.

Firmware image:

- `hbprobe.bin` size: `0x90340`
- app partition free: `0x6fcc0` (44%)

## Test Logs

Raw host logs:

- `capture/prle_force_rle_validation_20260619/default_density_lowclk_40m.log`
- `capture/prle_force_rle_validation_20260619/forced_density_lowclk_40m.log`
- `capture/prle_force_rle_validation_20260619/default_density_highclk_10m.log`
- `capture/prle_force_rle_validation_20260619/forced_density_highclk_10m.log`
- `capture/prle_force_rle_validation_20260619/default_after_forced_density_highclk_10m.log`

Wiring/profile:

- local product wiring
- `GPIO17 -> GPIO16` external RX clock
- PRLE direct-internal-pair mode
- `rx_clock=external`
- `rx_clk_gpio=16`
- `rx_sample_edge=pos`

## Results

### Low-Density Input, 40 MHz

`density-lowclk` is already low entropy, so default mode naturally attempts RLE.

| Mode | raw_overflow | rle_frames | raw_frames | rle_emit | rle_abort | group_raw | entropy checks | raw forced | encode avg/max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| default | 210 | 17 | 0 | 136 | 0 | 0 | 136 | 0 | 1135 / 2340 us |
| force RLE | 227 | 15 | 0 | 120 | 0 | 0 | 0 | 0 | 1280 / 2534 us |

This confirms forced mode does not break the RLE path. The 40 MHz overflow is
the existing direct-internal-pair throughput issue: the pair encoder takes about
1.1-1.3 ms per 32 KB block while the 40 MHz block interval is about 404 us.

### High-Density Input, 10 MHz

`density-highclk` is high entropy and normally goes to group RAW. This is the
important validation case.

| Mode | raw_overflow | rle_frames | raw_frames | rle_emit | rle_abort | raw_emit | group_raw | entropy checks | raw forced | encode avg/max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| default | 0 | 0 | 8 | 0 | 0 | 0 | 8 | 64 | 64 | 110 / 230 us |
| force RLE | 0 | 0 | 8 | 64 | 64 | 64 | 0 | 0 | 0 | 1365 / 2238 us |
| default after forced | 0 | 0 | 8 | 0 | 0 | 0 | 8 | 64 | 64 | 112 / 252 us |

The forced run proves the switch bypasses the entropy raw-force path:

- entropy checks drop to zero
- group-raw shortcut is not used
- RLE emit is called for all 64 pair frames
- every high-entropy RLE attempt aborts and falls back to RAW

The default-after-forced run proves selector 7 does not leak into later default
runs.

## Product Implication

The validation switch works and is isolated to `la-parlio-rle-psram-bench`.
It should not be used in product capture. The high-density forced run shows why
the entropy guard is necessary: forcing RLE on high-entropy data changes encode
time from about 110 us to about 1365 us per block.

For the 40 MHz product PRLE target, the remaining work is not this switch. The
next product optimization should focus on the live 40 MHz path:

- direct-internal-block mode rather than direct-internal-pair for 40 MHz
- balanced dual-worker scheduling
- avoiding all-RAW shortcuts during validation only when specifically requested
- keeping entropy-guided product behavior for real captures
