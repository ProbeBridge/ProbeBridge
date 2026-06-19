# LA PRLE Gray16 External-Clock Continuity

Date: 2026-06-19

Base commit: `576be9f docs: validate product prle 30mb external capture`

## Scope

This step validates host-side PRLE decode and sample-continuity checking using
the second ESP32-P4 PARLIO TX testbench. No code was changed.

The test uses:

```text
TX pattern: gray16
HB LA path: direct-internal-block PRLE, two EP IN USB stream
RX clock: external GPIO16
RX sample edge: negative
PSRAM ring: 30MB
```

## 20MHz Result

TX:

```text
gray16 20000000 1 1
```

HB command:

```text
code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 20000000 \
  --active-channels 16 \
  --target-bytes 524288 \
  --payload-bytes 193536 \
  --psram-buffer-bytes 31457280 \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-drain-seconds 1 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --validate-prle-continuity \
  --infer-gray-map \
  --counter-kind gray16 \
  --discard-samples 4096 \
  --quiet
```

Result: PASS.

Key fields:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
usb_stream_submit/complete=16/16
sequence_errors=0
sorted_sequence_errors=0
prle-continuity ok=1 bad=0 duplicates=0 jumps=0 gray_hamming_bad=0
prle-gray-map ok=1 exact=65536/65536 transition_conflicts=0 non_onehot=0
expected_to_observed=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
```

This validates the PRLE decode path, block reordering, channel mapping, and
Gray16 continuity at 20MHz external clock.

## 40MHz Result

TX:

```text
gray16 40000000 1 1
```

Result: FAIL continuity.

Important counters remained clean:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
usb_stream_xfer_fail=0
sorted_sequence_errors=0
direct_edata_out_of_range_count=0
```

Continuity failed:

```text
prle-continuity ok=0
bad=396
duplicates=12
jumps=384
gray_hamming_bad=396
```

Gray-map inference:

```text
ok=0
exact=57088/65536
transition_conflicts=12
non_onehot=105
expected_to_observed=0,1,2,3,4,5,6,7,8,9,10,11,12,13,15,14
```

The bit14/15 swap in this failed run is not stable proof of logical mapping
error because the 20MHz run maps all channels correctly. It is more consistent
with 40MHz sampling margin or signal-integrity errors.

## 40MHz Low-Drive Retest

TX:

```text
gray16 40000000 0 0
```

Result: FAIL continuity again.

Clean transport/capture counters:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
sorted_sequence_errors=0
```

Continuity:

```text
prle-continuity ok=0
bad=112
duplicates=3
jumps=109
gray_hamming_bad=112
```

Gray-map:

```text
ok=0
exact=52992/65536
transition_conflicts=21
non_onehot=112
expected_to_observed=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
```

Lower GPIO drive did not make 40MHz Gray16 reliable on the current jumper-wire
setup.

## 40MHz Positive-Edge Retest

TX:

```text
gray16 40000000 1 1
```

HB RX edge:

```text
rx_sample_edge=pos
```

Result: FAIL continuity.

Transport/capture counters were still clean:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
sorted_sequence_errors=0
```

Continuity:

```text
prle-continuity ok=0
bad=76
duplicates=4
jumps=72
gray_hamming_bad=76
```

Gray-map:

```text
ok=0
exact=21503/65536
transition_conflicts=1
non_onehot=76
expected_to_observed=0,1,2,3,4,5,6,7,8,9,10,11,12,14,13,13
```

Positive-edge sampling does not fix 40MHz reliability and makes channel
inference less stable than the 20MHz baseline.

## 40MHz Clock-GND Twist Retest

Hardware change:

```text
Added a GND wire twisted/wrapped with the TX GPIO17 -> HB GPIO16 external
clock jumper.
```

TX:

```text
gray16 40000000 1 1
```

HB RX edge:

```text
rx_sample_edge=neg
```

Result: FAIL continuity.

Capture/transport counters were clean:

```text
raw_overflow=0
encode_overflow=0
psram_overflow=0
direct_overwrite_risk_count=0
direct_edata_out_of_range_count=0
usb_stream_submit/complete=16/16
usb_stream_xfer_fail=0
sorted_sequence_errors=0
```

Continuity:

```text
prle-continuity ok=0
bad=369
duplicates=13
jumps=356
gray_hamming_bad=369
```

Gray-map:

```text
ok=0
exact=56032/65536
transition_conflicts=17
non_onehot=109
expected_to_observed=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
```

The added clock ground reference did not make the current 40MHz Gray16
jumper-wire link pass. The logical channel map inferred in this run is stable,
but sampled transitions still contain non-one-hot changes and continuity jumps.

## Conclusion

The PRLE host decode and continuity validator are functional: 20MHz Gray16
passes with perfect channel mapping and no sample continuity errors.

40MHz Gray16 fails continuity while the device-side capture, encode, PSRAM, and
USB block transport counters remain clean. Negative edge, positive edge, lower
TX drive, and a clock-GND twisted jumper all fail at 40MHz on the current
jumper-wire setup. Current evidence points to external 40MHz timing margin or
signal integrity, not PRLE block sequencing or decode logic.

## Next Step

Make 40MHz external-clock reliability a separate hardware/timing task:

- sweep RX sample edge and, if available, input delay/clock phase,
- test shorter/cleaner wiring or a board-level source,
- capture TX clock/data with DSLogic when available,
- keep 20MHz as the current validated external-clock PRLE decode baseline.
