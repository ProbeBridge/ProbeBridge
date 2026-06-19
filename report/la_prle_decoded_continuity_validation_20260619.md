# LA PRLE decoded continuity validation - 2026-06-19

## Base

- Base commit: `1d4d7d1 docs: add hb probe node product spec`
- Goal: start the next product task from `docs/hb_probe_node_product_spec.md`: validate PRLE decoded sample continuity, not only block sequence ordering.

## Product spec update

The long-term product spec was updated:

- `docs/hb_probe_node_product_spec.md`

Changes:

- HBPN Basic is now defined as `ESP32-P4 + RP2350`.
- P4 connects to RP2350 over GP-SPI2 QSPI/OSPI.
- RP2350 uses PIO for QSPI/OSPI slave, 30-75 MHz class SWD timing, and other variable-rate timing connections.
- HBPN+ is now defined as `ESP32-P4 + PH1P35MDG324/PH1P35MHG324`.
- HBPN+ uses the PH1P35M device as SWD/LA/bridge front-end and uses its SiP DDR RAM for deeper and faster LA capture.
- The old "base is P4-only" constraint was removed. The current P4-only LA path is now described as the active prototype path until RP2350 firmware/link work is ready.

## Host implementation

File changed:

- `code/hbprobe/tools/hbprobe_bulk.py`

Added:

- `iter_sigrok_logic_words(logic)`
- `validate_prle_continuity_words(words, kind, discard_samples, max_reported_errors)`
- CLI option:

```bash
--validate-prle-continuity
```

Behavior:

- Requires `--stream-usb`, because validation needs the PRLE blocks streamed back to the host.
- Forces the PRLE host stream path to retain blocks in memory even if no `.sr` output is requested.
- Decodes PRLE blocks with the existing PRLE decoder:

```text
PRLE PSRAM blocks
-> PRLE pair frames
-> 16-bit sample words
-> counter/gray continuity validator
```

Validation modes:

- `counter16`: strict binary counter continuity, using existing `validate_counter_words()`.
- `gray16`: PRLE-specific mapping-insensitive continuity check:
  - adjacent samples should have Hamming distance 1
  - duplicates are Hamming distance 0
  - multi-bit jumps are Hamming distance > 1
  - binary step is still reported as `binary_step_bad_count`, but not used as the pass criterion because physical channel order may be permuted.

Printed output:

```text
prle-continuity:
  kind
  ok
  samples
  checked
  bad
  duplicates
  jumps
  gray_hamming_bad
  binary_step_bad
  transition_mask
  missing_required
  preview
```

On validation failure, the command prints `prle-continuity-errors` and exits non-zero.

## Tests

Static checks:

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `git diff --check`: pass

Hardware pattern source:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind gray16 --base-hz 2500000 --timeout-ms 10000 --quiet
```

Pattern source reported:

```text
GPIO26..33,GPIO20,GPIO21,GPIO22,GPIO6,GPIO13,GPIO14,GPIO15,GPIO12 =
PARLIO_TX gray16 D0..D15
GPIO17 = TX clk out
GPIO17 is connected to GPIO16 for external RX clock
```

### PRLE continuity, positive sample edge

Command:

```bash
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge pos \
  --sample-rate 2500000 --active-channels 16 --target-bytes 131072 \
  --payload-bytes 193920 --psram-buffer-bytes 31457280 \
  --stream-usb --stream-ep-count 2 \
  --stream-chunk-size 65024 --stream-timeout-ms 1000 \
  --stream-drain-seconds 1 --no-active-status-poll \
  --validate-prle-continuity --counter-kind gray16 --discard-samples 64 \
  --timeout-ms 10000 --quiet
```

Result:

| Field | Value |
| --- | ---: |
| command exit | 2 |
| PRLE result class | `streaming_live` |
| blocks | 4 |
| frames | 4 |
| decoded samples | 64640 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| block sequence errors | 0 |
| sorted sequence errors | 0 |
| continuity ok | 0 |
| gray_hamming_bad | 130 |
| duplicates | 62 |
| jumps | 68 |
| missing_required mask | 0 |

Interpretation: positive edge is worse. The decoded stream has duplicate samples and multi-bit jumps despite clean block transport.

### PRLE continuity, negative sample edge

Command was the same except:

```bash
--rx-sample-edge neg
```

Result:

| Field | Value |
| --- | ---: |
| command exit | 2 |
| PRLE result class | `streaming_live` |
| blocks | 4 |
| frames | 4 |
| decoded samples | 64640 |
| raw_overflow | 0 |
| encode_overflow | 0 |
| psram_overflow | 0 |
| block sequence errors | 0 |
| sorted sequence errors | 0 |
| continuity ok | 0 |
| gray_hamming_bad | 6 |
| duplicates | 0 |
| jumps | 6 |
| missing_required mask | 0 |

First reported error sample indices:

```text
16160, 18144, 34304, 34336, 50496, 52480
```

Interpretation: negative edge is much better, but not clean. The first error at sample `16160` aligns with one 32320-byte direct PRLE input block interpreted as 16160 16-bit samples. This strongly suggests a direct block/frame boundary continuity issue rather than an in-frame PRLE decode issue.

### Too-small target check

A `target_bytes=32320` run produced no finalized PRLE frames:

| Field | Value |
| --- | ---: |
| direct_completed_blocks | 0 |
| frame_count | 0 |
| decoded samples | 0 |

This confirms the current direct-block path has a warmup/full-block threshold, so continuity validation needs a target that produces multiple finalized blocks.

## Conclusion

The new PRLE decoded continuity validator works and found a real product issue:

- USB block transport is ordered and complete.
- PRLE frame decode succeeds.
- The decoded sample stream is not yet continuous across all direct blocks.
- Negative RX edge is the better edge, but still has boundary jumps.

This is exactly why decoded continuity validation is needed. Block sequence checks alone are insufficient.

## Next plan

1. Diagnose the direct-block boundary continuity issue:
   - compare `bytes_observed`, `raw_bytes_encoded`, frame `sequence`, and direct block index per frame
   - check whether warmup skip or `s_prle_direct_next_block_byte` advances one block too far
   - verify whether each encoded block starts at the expected next sample
2. Add frame-level metadata to the host diagnostic print if needed:
   - frame sequence
   - block sequence
   - sample count
   - observed byte snapshot
   - raw encoded byte offset
3. Re-run gray16 continuity at 2.5 MHz, then scale to 10/20/40 MHz after boundary continuity is clean.
4. Keep `--validate-prle-continuity` as a product regression option for future PRLE changes.
