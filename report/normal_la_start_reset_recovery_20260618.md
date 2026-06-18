# Normal LA start/reset recovery - 2026-06-18

## Scope

Today's board does not have the 16 PARLIO TX stimulus wires connected, so this
test only covered LA control/start/reset behavior and the normal streaming
backend with internally clocked PARLIO sampling. It does not validate external
input signal correctness.

## Finding

The observed normal LA start failure was not caused by missing external wiring
or by heap allocation failure. It was caused by a stale normal LA USB IN
transfer left in flight after using bare `la-start`/`la-stop` without a host
reader on EP85.

Failure signature before the fix:

- `la_start_stage = 1` (`WAIT_USB_IDLE`)
- `la_start_error = 0x00000107` (`ESP_ERR_TIMEOUT`)
- `usb_inflight = 1`
- `internal_largest_free_block = 196608`

That means `hbprobe_la_start()` timed out in `hbprobe_la_wait_usb_idle()` before
PARLIO, bitscrambler, or buffer allocation.

## Changes

- Added explicit normal LA start diagnostics:
  - `la_start_stage`
  - `la_start_error`
  - `la_start_error_line`
  - `la_start_result`
- Changed firmware `LA_RESET` handling:
  - stop LA before reset cleanup
  - wait for normal LA USB IN to become idle
  - do not free USB/capture buffers while an EP85 transfer is still in flight
  - leave a diagnostic timeout instead of creating a dangling in-flight buffer
- Changed `hbprobe_bulk.py` reset handling:
  - after reset, read LA status
  - if `usb_inflight` is still set, drain EP85 and issue reset again
  - print start diagnostics when `LA_START` stalls the control transfer

## RAM conclusion

No RAM shortage was found in the normal start failure path.

Validated memory snapshots:

- idle after reset:
  - PSRAM free: `33166408`
  - PSRAM largest block: `33030144`
  - internal free: `317176`
  - internal largest block: `196608`
- normal LA active at 1 MHz:
  - internal free: about `266544`
  - internal largest block: `196608`

The static PRLE buffers are currently mapped to `.ext_ram.bss` in the build map,
so the previous concern that they consumed internal RAM is not current for this
build.

## Validation

Build:

```text
idf.py -C code\hbprobe build
hbprobe.bin size: 0x9a710
app partition free: 0x658f0 (40%)
```

Flash:

```text
idf.py -C code\hbprobe -p COM23 flash
Result: flashed and verified successfully
```

Normal capture, 1 MHz:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-capture --sample-rate-hz 1000000 --seconds 0.2 --quiet
Result: PASS
la_start_stage=11
la_start_error=0
rx_overflow=0
comp_overflow=0
usb_overflow=0
usb_inflight after stop=0
```

Reproduced old stale state:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-start --sample-rate-hz 10000000 --comp-policy auto
python code\hbprobe\tools\hbprobe_bulk.py la-stop
Observed after bare stop: usb_inflight=1
```

Recovery test:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-capture --sample-rate-hz 1000000 --seconds 0.1 --quiet
Result: PASS
la_start_stage=11
la_start_error=0
usb_complete_count=35
usb_stale_complete_count=0
usb_double_free_detected=0
```

5 MHz normal streaming diagnostic:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-capture --sample-rate-hz 5000000 --seconds 0.2 --quiet
Start succeeded, but normal streaming reported comp_overflow=1.
```

This is a backend throughput issue, not a start/reset issue. It confirms that
the next optimization work should move toward the bitscrambler-to-PSRAM backend
and avoid the normal comp queue path for high-rate LA capture.

## Next steps

1. Keep normal streaming as a low-rate/debug path.
2. Use bounded raw-buffer or PRLE PSRAM paths for high-rate work while the
   external 16-channel stimulus wiring is absent.
3. Optimize the bitscrambler-to-PSRAM backend first:
   - reduce ISR-side copies
   - increase block size / lower queue pressure
   - avoid the normal comp ring for sustained high-rate LA data
   - keep USB streaming decoupled from capture so capture does not stall on host
     reads.
