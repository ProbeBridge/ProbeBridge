# LA PRLE bounded stop and host continuity validation

Date: 2026-06-21
Base commit: 59b5809 (`la: pack prle frames into worker byte rings`)

## Scope

This task did not change ESP32-P4 firmware, BitScrambler programs, PRLE encoder hot path, PSRAM byte-ring logic, or USB streaming policy.

The only code change is host-side validation in `code/hbprobe/tools/hbprobe_bulk.py`:

- Add counter validation masks (`--counter-mask`, default `auto`).
- Add bounded duplicate tolerance (`--counter-max-repeat`).
- For PRLE captures, `auto` uses the resolved device channel map so masked counter validation can be run on active low-order channels.
- Print mask/width/repeat information in PRLE continuity output.

## Why this was needed

The PRLE stream can now stop cleanly on PSRAM high-water and upload remaining saved data, but product validation also needs host-side checks that sorted reassembly preserves frame order and sample continuity.

For partial-channel tests, full 16-bit counter validation is too strict because only a subset of channels is enabled. The host now supports masked counter validation such as `0x000f` or auto mask from the PRLE channel map.

## Tests

### Syntax check

Command:

```bash
python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py
```

Result: pass.

### 1MHz 4-channel masked counter sanity

Source:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 1000000 --data-drive 1 --clk-drive 1
```

Capture:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 1000000 --seconds 0.2 \
  --active-channels 4 --enabled-channels 0,1,2,3 \
  --prle-async-stream --async-depth 8 \
  --validate-prle-continuity --counter-kind counter16 \
  --counter-mask 0x000f --counter-max-repeat 1 \
  --stream-drain-seconds 5 --timeout-ms 30000 --quiet
```

Result:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `sorted_sequence_errors=0`
- `frame_seq_errors=0`
- `prle-continuity ok=1`
- `mask=0x000f`
- `checked=193023`
- `bad=0`
- `transition_mask=0x000f`

Conclusion: host PRLE decode, sorted reassembly, and masked counter validation are functional on a low-risk signal.

### 40MHz 7-channel bounded stop

Source:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000 --data-drive 1 --clk-drive 1
```

Capture:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 3 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --async-depth 8 \
  --stream-drain-seconds 10 --timeout-ms 60000 --quiet
```

Result:

- Classification: `bounded_full`
- `psram_full_stop_requested=1`
- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `observed=169343993`
- `raw_bytes_encoded=168956928`
- `bytes_written=44844148`
- `observed_rate=79.863 MB/s`
- `written_rate=21.149 MB/s`
- `frame_count=5238`
- `psram_block_finalized_count=767`
- `usb_stream_submit_count=767`
- `usb_stream_complete_count=767`
- `missing_sequences=0`
- `sorted_sequence_errors=0`
- `bad_headers=0`
- `invalid_payload_lengths=0`

Conclusion: the worker byte-ring path can run 40MHz/7ch until PSRAM high-water stop and upload the saved data in order. USB receives blocks out of raw endpoint order sometimes (`sequence_errors` before sorting), but sorted reassembly is clean.

### 40MHz 7-channel counter continuity

Capture:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-capture \
  --sample-rate 40000000 --seconds 0.05 \
  --active-channels 7 --enabled-channels 0,1,2,3,4,5,6 \
  --prle-async-stream --async-depth 8 \
  --stream-drain-seconds 5 --timeout-ms 30000 \
  --validate-prle-continuity --counter-kind counter16 \
  --counter-mask auto --quiet
```

Result:

- Device path remained clean:
  - `raw_overflow=0`
  - `encode_overflow=0`
  - `psram_overflow=0`
- Reassembly remained clean:
  - `sorted_sequence_errors=0`
  - `frame_seq_errors=0`
  - `missing_sequences=0`
- Counter data failed continuity:
  - `prle-continuity ok=0`
  - `mask=0x007f`
  - `bad=108005`
  - first typical jump: `0x7f -> 0x10 -> 0x01`

Conclusion: this is not a USB block ordering failure. It is a captured data/value continuity failure at the input waveform or sampling edge level. The current two-board jumper-wire setup is still not a reliable 40MHz counter validation source for 7 active channels.

## Notes

The current vendor command encoding rejects `--seconds 4` at 40MHz/16-bit raw equivalent because `target_bytes=320000000` exceeds the current control field. The 3-second test is enough to trigger PSRAM high-water bounded stop.

## Next work

1. Keep the host masked continuity validator.
2. Use a lower-skew source or a registered/edge-controlled test fixture for 40MHz counter continuity.
3. Add product CLI/HBView display that reports sorted sequence status separately from waveform continuity status.
4. Keep PRLE byte-ring firmware unchanged unless a deterministic low-speed continuity failure appears.
