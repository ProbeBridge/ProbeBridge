# LA BitScrambler Debug Capture Smoke Test

Date: 2026-06-13

## Goal

Flash the current ESP32-P4 HBProbe firmware and run the first no-jumper smoke test for the PARLIO RX BitScrambler debug capture path.

## Flash Procedure

The running HBProbe device was first switched into ROM download mode using the existing DAP vendor command:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py boot-rom --timeout-ms 5000
```

The device re-enumerated as:

```text
/dev/cu.usbmodem11301
```

Firmware was flashed with:

```bash
source /Users/franklong/esp/esp-idf/export.sh >/dev/null 2>&1
idf.py -p /dev/cu.usbmodem11301 flash
```

Flash result:

- ESP32-P4 detected, revision v1.3.
- App image `hbprobe.bin` flashed and verified.
- Final reset completed.

## Issues Found And Fixed

### macOS libusb interface claim failure

After flashing, macOS/libusb could read EP0 control requests but returned `Pipe error` when claiming vendor interfaces. This affected `la-status` and `la-debug-reorder` because they only need EP0 control requests but the tool still tried to claim the LA interface.

Fix:

- Added `claim` and `configure` options to `find_device()`.
- Changed LA control/debug commands to use `claim=False, configure=False`.
- Normal bulk benchmark/capture paths still claim interfaces.

### Debug capture allocation failure

The first `LA_DEBUG_CAPTURE_START` returned a STALL. `LA_DEBUG_CAPTURE_INFO` showed:

```text
last_error = 257
```

This is `ESP_ERR_NO_MEM`. The debug capture path was calling the full LA stream allocator, which also allocates the normal raw queues and 8 x 64 KiB compressed PSRAM blocks. The debug path only needs the PARLIO DMA payload and debug capture buffer.

Fix:

- Split out `hbprobe_la_alloc_debug_buffers()`.
- The full LA stream path still allocates the full raw/compressed ring.
- The debug capture path now allocates only:
  - `s_parlio_payload`
  - `s_debug_capture`

## Smoke Test

Command:

```bash
code/hbprobe/.venv/bin/python code/hbprobe/tools/hbprobe_bulk.py \
  la-debug-reorder \
  --sample-rate-hz 1000000 \
  --preview-samples 32 \
  --raw-output /tmp/hbprobe_la_bs.raw \
  --decoded-output /tmp/hbprobe_la_samples.csv
```

Result:

```text
capture info: {
  'magic': 1279345730,
  'version': 1,
  'state': 2,
  'sample_rate_hz': 1000000,
  'requested_len': 4096,
  'captured_len': 2048,
  'captured': 1,
  'overflow': 0,
  'last_error': 0
}
decoded samples: 1024
preview: 0x0103 repeated
```

Interpretation:

- EP0 control path works on macOS without claiming LA interface.
- Firmware can start PARLIO RX + RX BitScrambler debug capture.
- The debug callback receives DMA output and stores it in the fixed debug buffer.
- PC can read the raw BitScrambler output and decode it into 16-bit samples.
- No controlled input pattern was connected, so this validates the capture path only, not channel/sample ordering.

The no-jumper preview being stable at `0x0103` is acceptable for this smoke test because the LA inputs are not being driven by a known pattern.

## Next Hardware Step

Next validation should use a controlled low-speed input pattern. Since only one P4 board is available, prepare a small loopback pattern test with explicit jumper wiring before asking for hardware changes.

Recommended first loopback:

- Generate a slow walking/static pattern on a few spare GPIOs.
- Jumper those outputs into selected LA input pins.
- Run `la-debug-reorder --expected-pattern ...` or add a reduced-channel compare mode if needed.

The DSLogic should be connected only after the low-speed loopback path works, so it can verify the physical waveform and sample phase.

