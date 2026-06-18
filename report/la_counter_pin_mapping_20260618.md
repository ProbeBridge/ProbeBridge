# LA Counter Pin Mapping Verification - 2026-06-18

## Baseline

- Base commit: `5ccaf68 la: sync hardware pattern payload before tx dma`
- Requested mapping basis: `3b5d7cbd77ad680d8c348c090d8a7ade2085bac3`
- Firmware `la_rx_chmajor_4s_16ch.bsasm` is byte-for-byte identical to `3b5d7cbd`.
- Current product pin tables match the `3b5d7cbd` wiring model.

## Pin Mapping Used

| LA channel | RX GPIO | TX counter GPIO |
|---:|---:|---:|
| D0 | GPIO39 | GPIO26 |
| D1 | GPIO40 | GPIO27 |
| D2 | GPIO41 | GPIO28 |
| D3 | GPIO42 | GPIO29 |
| D4 | GPIO43 | GPIO30 |
| D5 | GPIO44 | GPIO31 |
| D6 | GPIO45 | GPIO32 |
| D7 | GPIO46 | GPIO33 |
| D8 | GPIO47 | GPIO20 |
| D9 | GPIO48 | GPIO21 |
| D10 | GPIO49 | GPIO22 |
| D11 | GPIO50 | GPIO6 |
| D12 | GPIO52 | GPIO13 |
| D13 | GPIO53 | GPIO14 |
| D14 | GPIO54 | GPIO15 |
| D15 | GPIO11 | GPIO12 |

Clock loopback:

- TX clock: `GPIO17`
- RX external clock input: `GPIO16`
- Hardware connection: `GPIO17 -> GPIO16`

Important correction:

- `GPIO11 -> GPIO12` is the D15 data loopback only.
- `GPIO11/GPIO12` are not connected to `GPIO17/GPIO16`.

## Test Method

Used the hardware PARLIO TX pattern generator:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start \
  --hw-kind gray16 --base-hz 1000000 --timeout-ms 10000
```

Captured via direct raw-buffer path with external RX clock:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture-raw-buffer \
  --sample-rate 1000000 \
  --rx-clock external --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --payload-bytes 1048576 --target-bytes 65536 \
  --rx-bytes 32768 --seconds 1 \
  --read-window first --read-bytes 65536 \
  --output capture/counter_mapping_20260618/gray16_ext1m_neg.raw \
  --sr-output capture/counter_mapping_20260618/gray16_ext1m_neg.sr \
  --quiet --timeout-ms 10000
```

Also captured `--rx-sample-edge pos` for comparison.

## Result

Negative edge:

- `rx_overflow=0`
- `edata_out_of_range=0`
- `descriptor_wrap_count=0`
- `capture_done=1`
- First decoded Gray samples:
  - `5688 5688 5689 5689 568b 568b 568a 568a ...`
- After Gray-to-binary:
  - `64f0 64f0 64f1 64f1 64f2 64f2 64f3 64f3 ...`
- Delta check over 8191 transitions:
  - `delta=1`: 4100
  - `delta=0`: 4090
  - one non-0/1 discontinuity near boundary
- Monotonic 0-or-1 delta: `8190/8191`
- Gray Hamming distance over first 8191 transitions:
  - 0-bit change: 4088
  - 1-bit change: 4100
  - rare boundary/edge anomalies: 3

Decoded channel edge-rate order:

```text
D0, D1, D2, D3, D4, D5, D6, D7, D8, D9, D10, D11, D12, D13, D14, D15
```

Positive edge:

- `rx_overflow=1`
- Gray-to-binary sequence is not stable.
- Edge-rate ranking starts with high channels (`D14/D15`), indicating sampling near the transition phase.
- Not suitable for this loopback clock/data relationship.

## Conclusion

The `3b5d7cbd` channel and pin mapping is correct on this local board with the current wiring.

For external-clock capture using `GPIO17 -> GPIO16`, the correct sample edge is:

```text
--rx-sample-edge neg
```

`gray16` is the preferred mapping test pattern. Binary `counter16` is less useful at the transition edge because many bits change at the same counter step, making it easier to sample mixed transition states.

## Remaining Note

The decoded Gray sequence repeats each value twice in this setup. That does not indicate channel mapping failure; it means the capture sees two samples per effective Gray update under the current PARLIO TX/RX clock relationship. It should be handled separately from channel-order validation.
