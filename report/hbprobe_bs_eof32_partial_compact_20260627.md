# HBProbe BS EOF=32 Partial/Compact Check - 2026-06-27

## Goal

Test the hypothesis that setting fixed PARLIO EOF to 32 bytes causes each DMA RX
segment to contain exactly 32 extra bytes, and that skipping those 32 bytes can
recover a continuous `counter16` sample stream after PARLIO RX -> BitScrambler.

## Instrumentation

Extended the standalone PARLIO RX -> BitScrambler debug path only:

- optional compact buffer: append only `edata->recv_bytes` valid callback data
  in callback order;
- partial callback log: first 128 records of
  `payload_offset, recv_bytes, observed_before`;
- host CLI can read `fixed`, `compact`, or `partial-log` source after one
  capture.

Production LA input/encoder code was not changed.

## Test

Command shape:

```text
hb_la_bs_standalone_debug.py
  --sample-rate-hz 1000000
  --samples 1024
  --pinmap macos
  --rx-clk-gpio 16
  --rx-sample-edge neg
  --enabled-mask 0xffff
  --raw-mask 0xffff
  --pattern counter16
  --program-shape pipeline
  --prefetch true
  --eof-on upstream
  --eof-bytes 32
  --compact
  --read-source compact
```

Artifacts:

- `artifacts/gate4_mac/bs_boundary_20260627/eof32_1024_compact.json`
- `artifacts/gate4_mac/bs_boundary_20260627/eof32_1024_compact.raw`
- `artifacts/gate4_mac/bs_boundary_20260627/eof32_1024_partial_log.json`

Build/flash:

- `hbprobe.bin` built successfully, size `0x77540`.
- Main P4 board flashed successfully.
- TX board restarted as `counter16 1000000 1 1`.

## Results

Device summary:

```text
requested output bytes = 2048
compact_bytes          = 2105
partial callbacks      = 66
partial_min/max        = 25 / 32 bytes
partial_log_overflow   = 0
pattern first_bad      = sample 1
```

The partial log starts as:

```text
idx  observed_before  payload_offset  recv_bytes
0    0                0               25
1    25               4032            32
2    57               8064            32
3    89               12096           32
4    121              16128           32
...
```

Length distribution:

```text
25B: 1 callback
32B: 65 callbacks
```

This is not "valid data plus an extra 32 bytes" per DMA RX. Each callback is
itself about 32 bytes, and the destination payload offsets jump by one 4032-byte
GDMA descriptor node each time.

Offline skip checks on the compact stream did not recover a continuous counter:

- raw compact stream: `bad_samples=1023`, first bad at sample 1;
- dropping 1/2/4/8/16/24 bytes from the head or tail of every callback still
  failed at sample 1;
- dropping 32 bytes per callback leaves no sample data.

## Conclusion

The `eof=32` hypothesis is false for the current IDF PARLIO RX + BS path:

- DMA RX does not produce "normal data + 32B extra" chunks.
- It produces short EOF-sized partial callbacks, mostly 32B each, written at
  sparse 4032B descriptor offsets.
- Skipping 32B cannot recover a continuous sample stream; it removes the whole
  callback payload.

The useful lesson is that fixed EOF directly changes how PARLIO/GDMA descriptors
complete. If the product path keeps fixed EOF, it must treat callback payloads as
fragments and assemble a logical stream explicitly; fixed `s_payload + block *
32256` addressing is not sufficient at small EOF sizes.
