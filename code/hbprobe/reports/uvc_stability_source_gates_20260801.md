# UVC stability acceptance snapshot (2026-08-01)

Branch: `experiment/esp32p4-uvc-h264`

Firmware: `build_uvc_h264/hbprobe.bin`

SHA-256: `AFF68BE480C0B324482395898937CDEC5F53ADA72B7129032D202C530024519C`

## Source gates

Test module: `tests/test_uvc_stability_source.py`

```powershell
python -m unittest discover -s tests -p test_uvc_stability_source.py
$env:UVC_STABILITY_ENFORCE_GAPS='1'
python -m unittest discover -s tests -p test_uvc_stability_source.py
```

Normal and strict results: 9/9 passed. No expected-gap skip remains.

The gates cover:

- Separate Preview and H.264 VS interfaces and IN endpoints.
- Internally consistent HS/FS descriptors and frame intervals.
- Independent YUY2 and H.264 payload semantics.
- Probe/Commit, transfer failure, reset, and buffer-ownership lifecycle.
- Descriptor, encoder, sensor, and Encoding Unit parameter agreement.
- P4 CSI-to-ISP YUV420 sizing, cache invalidation, startup order, and source
  recovery policy.

## Hardware results

- Cold boot: no ISP/CSI error; continuous CSI reached 250/250 frames with zero
  application drop.
- H.264: 1280x720, nominal 25 fps. A 60-second Media Foundation capture
  returned 1495 samples at 24.91 fps; FFmpeg `-xerror` decoded 1501 frames
  without an error.
- Reopen: 5/5 same-process cycles and 20/20 fresh-process cycles passed;
  every Flush succeeded and the previous second-open `E_HANDLE` did not recur.
- Preview: 640x360 YUY2 at 10 fps, 3/3 reopen cycles passed.
- Concurrent streams: 3/3 cycles passed at approximately H.264 25 fps plus
  Preview 10 fps. H.264 continued after independently flushing Preview.
- Recovery: a temporary one-shot CSI failure was injected while Media
  Foundation was capturing. The firmware rebuilt sensor/CSI/ISP after a
  250 ms backoff, forced a new H.264 IDR/SPS/PPS generation, and the same host
  session completed 300 samples at 25.01 fps. FFmpeg decoded all 300 frames
  with `-xerror`. The fault injection was removed before the final build.
- USB reset/re-enumeration: cold reset followed by capture passed. Windows
  `pnputil /restart-device` could not be run because the terminal was not
  elevated; device status remained `OK` afterward.

## Scope boundary

- The current OV2710 sensor table is 1280x720 RAW10 at 25 fps. The ESP32-P4
  encoder's 1080p30 capability does not by itself provide a 1080p30 sensor
  mode; that mode needs a separate validated OV2710 register table.
- The Preview stream is uncompressed YUY2, not a second H.264 encoder stream.
  The datasheet's dual-H.264 aggregate 1080p30 limit therefore does not apply
  to the current stream pair, although USB/PSRAM load is covered by the
  concurrent test.
- Sensor 3A remains disabled by design for this milestone.
- Physical unplug/replug and Windows sleep/resume remain manual acceptance
  tests because they require user control of hardware or the workstation.
