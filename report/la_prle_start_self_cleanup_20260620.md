# LA PRLE Start Self-Cleanup - 2026-06-20

## Context

HBView start briefly entered capture and then returned to idle without waveform.
Direct host command reproduced the firmware-side failure at
`HBPROBE_REQ_LA_PRLE_BENCH_START` (`0x5e`) as a USB pipe error.

The important constraint is product behavior: every HB LA capture start must
clean and initialize its own firmware state. The PC should not be required to
send a separate cleanup/release command before starting capture.

## Root Cause

The previous PRLE capture keeps the 30 MB PSRAM ring after stop so the host can
upload the bounded capture result. That is expected.

The failing path was not simple PSRAM allocation. The stale state was the PRLE
USB stream bookkeeping: if an LA IN transfer stayed in flight after a host-side
timeout/interruption, `hbprobe_la_session_start_prepare()` stopped the stream
and waited up to 100 ms for idle. If it did not become idle, start returned
`ESP_ERR_TIMEOUT` (`0x107` / decimal 263), causing the EP0 vendor request to
STALL and the host to see `Pipe error`.

## Firmware Change

Changed `code/hbprobe/main/hbprobe_la.c`:

- Added `hbprobe_la_prle_usb_stream_stop_and_recover()`.
- On normal stop, it waits for PRLE USB stream idle as before.
- If stale IN transfers remain, it closes and reopens only LA IN endpoints
  `0x85`/`0x86`, resets PRLE USB stream bookkeeping, and lets the next capture
  start proceed.
- Wired this helper into:
  - `hbprobe_la_session_start_prepare()`
  - `hbprobe_la_prle_bench_release_buffers_ex(false)`

This keeps DAP/bridge/CDC endpoints untouched.

TinyUSB in this tree has no public endpoint abort API. `usbd_edpt_close()` may
still deliver a late completion, so the code treats recovered completions as
stale state and resets PRLE stream accounting before starting the next session.

## Build

Built with ESP-IDF 6.2:

```text
idf.py build
hbprobe.bin binary size 0x91330 bytes
smallest app partition free: 0x6ecd0 bytes (43%)
```

## Flash

Flashed the main HBProbe board by USB Serial/JTAG role binding:

- HBProbe main board serial: `30:ED:A0:E3:49:09`
- Testbench board serial: `30:ED:A0:E3:10:EF`

The workflow flashed `/dev/cu.usbmodem11101` and recovered the app. Post-flash
`la-status` succeeded.

## Test

Command used twice back-to-back:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate-hz 40000000 \
  --active-channels 8 \
  --target-bytes 500000 \
  --psram-buffer-bytes 31457280 \
  --payload-bytes 193536 \
  --stream-usb \
  --stream-ep-count 1 \
  --stream-timeout-ms 10000 \
  --quiet
```

Results:

| Run | Start result | raw_overflow | encode_overflow | psram_overflow | USB submit/complete | stale | last_error |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | pass | 0 | 0 | 0 | 15/15 | 0 | 0 |
| 2 | pass | 0 | 0 | 0 | 15/15 | 0 | 0 |

The second run started successfully while the previous 30 MB PSRAM capture was
still retained. This validates that start-side cleanup is now handled inside
firmware and does not require a host release command.

## Notes

After the test, `la-status` still shows low PSRAM free space because the latest
bounded capture remains retained for upload. That is expected product-path
behavior. A subsequent capture start now cleans/reinitializes this state itself.

HBView still has a separate read-only status diagnostic change pending so UI
automation can check whether a finished acquisition produced view data.

## Next

Use HBView against this firmware and verify:

- clicking Start no longer immediately fails at PRLE `0x5e`;
- finite capture auto-stops and displays waveform;
- status diagnostics show `have_view_data=true` and nonzero sample count after
  completion.
