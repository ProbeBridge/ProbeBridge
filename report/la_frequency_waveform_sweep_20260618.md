# LA Frequency Waveform Sweep - 2026-06-18

## Scope

User request: place generated waveform files under `capture/` and test waveforms at multiple frequencies up to 40 MHz.

This run used the existing direct PSRAM raw-buffer path:

- `indirect_mount=false`
- external RX clock on GPIO16
- generated TX clock on GPIO17
- data loopback per the current product/old wiring profile
- no normal LA streaming encode path
- raw readback converted to Sigrok `.sr`
- `.sr` automatically converted to DSView `.dsl`

## Host Tool Change

Changed `code/hbprobe/tools/hbprobe_bulk.py` so waveform-style outputs use `capture/` by default when the user passes a bare filename:

- `write_sigrok_sr()` now normalizes bare filenames to `capture/<name>`.
- `write_sigrok_sr()` and `write_prle_raw_blocks()` create parent directories.
- generated `.dsl` output follows the final `.sr` path.
- raw-buffer readback prints and returns the actual normalized output path.
- PRLE stream decode/decoder calls use the actual normalized output path.

Explicit paths are preserved. For example `/tmp/a.sr` and `capture/foo/a.sr` are not rewritten.

Validation:

```text
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py skill/sr_to_dsview_fast.py
la-raw-to-sr --sr-output hbprobe_bare_path_test.sr wrote:
  capture/hbprobe_bare_path_test.sr
  capture/hbprobe_bare_path_test.dsl
```

Temporary validation files were removed.

## Output Directory

Waveform files from this sweep are under:

```text
capture/la_freq_sweep_20260618/
```

Each capture has matching `.raw`, `.sr`, `.dsl`, and command `.log` files. Summary JSON files:

- `gray16_sweep_summary.json`
- `gray16_corrected_rxclk_sweep_summary.json`
- `counter16_rxclk_sweep_summary.json`
- `gray16_lowfreq_retry_summary.json`

## Important Clock Finding

For the 16-bit PARLIO TX pattern generator, the observed callback-window byte rate shows:

```text
actual RX sample rate ~= 2 * --base-hz
```

Examples:

- `base=2.5 MHz` gives about `10 MB/s`, matching `5 MHz * 2 bytes/sample`.
- `base=20 MHz` gives about `79 MB/s`, matching `40 MHz * 2 bytes/sample`.

So the corrected sweep uses:

```text
target sample rate = 2 * base_hz
```

## Gray16 Corrected Sweep

Pattern: `gray16`

| Target sample | base_hz | Result | rx_overflow | Callback window | Sequence check |
|---:|---:|---:|---:|---:|---:|
| 1 MHz | 500 kHz | USB control start/release failed | 0 | n/a | n/a |
| 2 MHz | 1 MHz | USB control start/release failed | 0 | n/a | n/a |
| 5 MHz | 2.5 MHz | capture_done=1 | 0 | 9.99 MB/s | 1 bad delta |
| 10 MHz | 5 MHz | capture_done=1 | 0 | 19.97 MB/s | 5 bad deltas |
| 20 MHz | 10 MHz | capture_done=1 | 0 | 39.58 MB/s | 32 bad deltas |
| 40 MHz | 20 MHz | capture_done=1 | 0 | 78.95 MB/s | 125046 bad deltas |

The 5/10/20 MHz corrected captures are broadly coherent. The 40 MHz capture has no front-end overflow and reaches near-theoretical raw byte rate, but decoded Gray content shows repeated low-bit cycling and high bits not changing in the captured window. This needs follow-up on TX pattern phase/output or sampling edge, not raw-buffer bandwidth.

## Initial Gray16 Sweep

The initial sweep used `base_hz == requested frequency`, so actual sample rate was about 2x the nominal rate. It still produced valid capture files for 1/2/5/10/20/40 MHz base settings, all with:

```text
capture_done=1
rx_overflow=0
edata_out_of_range=0
```

The 20 MHz and 40 MHz base settings both observed about 78-79 MB/s callback-window throughput, indicating the generated/received clock path is capped around the 40 MHz sample-rate class.

## Counter16 Sweep

Pattern: `counter16`

| Target sample | base_hz | Result | rx_overflow | Callback window | Sequence check |
|---:|---:|---:|---:|---:|---:|
| 5 MHz | 2.5 MHz | capture_done=1 | 0 | 9.98 MB/s | many bad deltas |
| 10 MHz | 5 MHz | capture_done=1 | 0 | 19.97 MB/s | many bad deltas |
| 20 MHz | 10 MHz | capture_done=1 | 0 | 39.54 MB/s | many bad deltas |
| 40 MHz | 20 MHz | capture_done=1 | 0 | 79.11 MB/s | many bad deltas |

This is expected to be much more sensitive than Gray because many data bits switch together. It is useful for stress, but not a clean pass/fail channel mapping test without tighter sampling phase control.

## Low-Frequency Retry Note

Corrected 1/2 MHz `gray16` retry failed before capture:

- 500 kHz pattern start timed out on EP0.
- 1 MHz immediately reported device not found.
- Device recovered afterward and returned to idle with PSRAM released.

This appears to be a USB/control-path or low-frequency PARLIO TX start issue, not a raw capture overflow.

## Conclusions

The direct raw-buffer capture path can receive up to the 40 MHz x 16ch class without RX overflow in this test:

- 40 MHz corrected Gray16: `rx_overflow=0`, callback-window about `78.95 MB/s`.
- 40 MHz Counter16: `rx_overflow=0`, callback-window about `79.11 MB/s`.

The generated waveform files are present in `capture/la_freq_sweep_20260618/`.

Remaining issue is waveform correctness at 40 MHz:

- Gray16 content at 40 MHz shows low-bit cycling/high-bit stagnation.
- Counter16 shows many sequence errors because simultaneous bit switching is phase sensitive.
- Need next-step investigation of PARLIO TX clock/data relationship, sample edge, and whether the TX pattern source or BitScrambler lane capture is limiting high-bit correctness at 40 MHz.

## Suggested Next Step

Run a phase/edge sweep at 20/40 MHz:

- `gray16`, `counter16`, and `walking16`
- RX edge `neg` and `pos`
- base_hz values `10 MHz` and `20 MHz`
- capture only small bounded bursts
- compare channel edge counts and Gray monotonic decode

This should identify whether the issue is RX sample edge, TX data setup/hold, or channel lane mapping at high speed.
