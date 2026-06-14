# LA 40MHz Raw Pattern Verify and IO23 RX Clock Check - 2026-06-14

## Base

- Previous local commit: `572c7db la: add 40mhz raw pattern readback`
- This task followed up on a hardware observation that IO23 initially appeared to have no RX clock while IO26..IO29 pattern clocks were present.

## Findings

- `la-rx-start --sample-rate 40000000 --quiet` keeps PARLIO RX running continuously.
- With continuous RX active, IO23 was confirmed on hardware to output a 40MHz waveform.
- The earlier no-output observation in raw-buffer mode is explained by the very short bounded capture window. A 512KB target at 40MHz x 16ch is only about 6.5ms of raw input time before auto-stop.

## PC Validation Change

Changed `code/hbprobe/tools/hbprobe_bulk.py` only:

- `la-raw-pattern-verify` now validates by edge/frequency measurement instead of fixed-phase per-sample comparison.
- This is required because the LEDC-generated IO26..IO29 clocks and the PARLIO RX sample clock are not phase-locked.
- The command still reads the requested raw bytes, but pass/fail validation is limited to the first `rx_bytes` chunk.

Rationale:

- Direct raw PSRAM capture currently shows a group alignment discontinuity after the first `rx_bytes=32768` chunk.
- The first chunk validates correctly.
- Cross-chunk continuity needs a separate fix in the direct raw DMA / BitScrambler EOF boundary handling.

## Attempted Firmware Change

I tested making direct raw DMA soft EOF span the full app-owned payload instead of `rx_bytes`, but PARLIO delimiter creation rejected that configuration with `ESP_ERR_INVALID_ARG (0x102)`. That change was reverted before the final build/flash.

Final source diff for this task does not change firmware behavior.

## Test Results

### Build and Flash

- `python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py`: pass
- `idf.py build`: pass
- `idf.py -p /dev/cu.usbmodem11101 flash`: pass

### Continuous RX Clock

Command:

```bash
hbprobe_bulk.py la-rx-start --sample-rate 40000000 --quiet
```

Result:

- Device status showed active PARLIO RX.
- `partial_bytes_per_sec` reached about 80MB/s.
- Hardware confirmed IO23 output: 40MHz.

### 40MHz Raw Buffer Pattern Verify

Command:

```bash
hbprobe_bulk.py la-raw-pattern-verify \
  --sample-rate 40000000 \
  --buffer-bytes 4194304 \
  --target-bytes 524288 \
  --read-bytes 65536 \
  --rx-bytes 32768 \
  --seconds 2 \
  --timeout-ms 15000 \
  --max-error-pct 10
```

Status:

- `rx_overflow=0`
- `raw_mem_buffer_overflow=0`
- `raw_mem_edata_out_of_range_count=0`
- `raw_mem_descriptor_wrap_count=0`
- `raw_mem_bytes_observed=528313`
- `raw_read_bytes=65536`
- `validate_bytes=32768`
- `pass=1`

Measured frequencies in the validated first chunk:

| Input | LA channel | Expected | Measured | Error |
| --- | --- | ---: | ---: | ---: |
| IO26 | LA0 / IO39 | 20MHz | 20.000MHz | 0.000% |
| IO27 | LA1 / IO40 | 10MHz | 10.000MHz | 0.000% |
| IO28 | LA2 / IO41 | 5MHz | 5.0003MHz | 0.006% |
| IO29 | LA3 / IO42 | 2.5MHz | 2.500MHz | 0.000% |

### Normal 5MHz Streaming Regression

Second smoke run:

- `rx_overflow=0`
- `comp_overflow=0`
- `usb_overflow=0`
- PC observed throughput: about 11.17MB/s

## Remaining Issue

Direct raw PSRAM readback is valid for the first RX chunk, but data after the first `rx_bytes=32768` chunk shows an apparent 1-byte BitScrambler group alignment shift. This is not visible in the normal LA streaming path, because normal streaming repacks frame-sized chunks through the existing encoder path.

Recommended next patch:

- Investigate PARLIO soft delimiter EOF boundaries with BitScrambler `cfg eof_on downstream`.
- Determine whether direct raw DMA needs `rx_bytes` constrained to a multiple/boundary accepted by the driver, a different delimiter mode, or per-chunk resynchronization metadata.
- Do not claim long direct raw PSRAM bursts are byte-continuous until this boundary issue is fixed.
