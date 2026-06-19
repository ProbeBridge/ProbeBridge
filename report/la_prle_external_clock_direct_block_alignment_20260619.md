# LA PRLE external-clock direct-block alignment - 2026-06-19

## Base

- Base before this task: `1de62e2 la: fix bitscrambler lane order`
- Main firmware build: passed with `python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build`
- Main firmware flash: image write succeeded; the macOS helper still reports failure after flashing because the ROM serial port re-enumerates and the helper retries the stale `/dev/cu.usbmodem11101` path. Manual `reset-to-app` with `/dev/cu.usbmodem0001A00000001` restored the app.

## Files changed

- `code/hbprobe/main/hbprobe_la.c`
- `code/esp32p4_tb/README.md`
- `skill/hbprobe-p4-macos-workflow/SKILL.md`
- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

## TX edge result

The ESP32-P4 TX testbench uses:

- `shift_edge = PARLIO_SHIFT_EDGE_POS`
- `PARLIO_BIT_PACK_ORDER_LSB`

ESP-IDF documents `PARLIO_SHIFT_EDGE_POS` as shifting data on the positive/rising edge. Therefore the HB LA board should sample this testbench from the external clock on the negative/falling edge:

```text
TX GPIO17 -> LA GPIO16
--rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg
```

This convention was written into the testbench README and the macOS workflow skill.

## Testbench helper

Added macOS workflow commands:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern gray16 --frequency-hz 40000000
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-pattern stop
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py tb-send "status"
```

Default TX testbench serial port on this bench is `/dev/cu.usbmodem11401`.

## Firmware fix

Direct PARLIO DMA payload mode previously assumed the first received DMA byte mapped to `payload[0]`. With `indirect_mount=false`, `edata->data` can start at another offset inside the app-owned circular payload.

The PRLE direct-block ISR now:

- Records the first real `edata->data` offset inside the direct payload.
- Skips the partial physical block that contains that origin.
- Enqueues blocks only after a complete physical `32256B` block boundary has been crossed.
- Uses a monotonic acquisition sequence starting at zero for direct-block frames.
- Keeps the existing pair-lane rotation compensation: logical pair0 reads raw pair7, logical pair1 reads raw pair0, etc.

Normal LA streaming, USB aggregation, RLE policy, and BitScrambler program were not changed.

## 40MHz direct-block PRLE result

Command used:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --sample-rate 40000000 \
  --active-channels 16 \
  --target-bytes 1048576 \
  --psram-buffer-bytes 31457280 \
  --payload-bytes 193536 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --stream-usb \
  --stream-ep-count 2 \
  --stream-chunk-size 65024 \
  --stream-timeout-ms 50 \
  --stream-drain-seconds 2 \
  --validate-prle-continuity \
  --counter-kind gray16 \
  --discard-samples 512 \
  --quiet
```

After the direct-block origin fix:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_overwrite_risk_count=0`
- `direct_edata_out_of_range_count=0`
- `usb_stream_submit_count=32`
- `usb_stream_complete_count=32`
- `usb_stream_xfer_fail_count=0`
- `usb_stream_stale_complete_count=0`
- `raw_queue_high_watermark=4/5` to `5/5`

The frame sequence now starts at zero and follows acquisition order. The previous large frame-boundary jump caused by wrong physical block origin is fixed.

## Remaining Gray16 issue

Gray continuity still does not fully pass at 40MHz. The failure is no longer an overflow or frame-order failure.

Observed after analysis:

- Low-order transition mapping is mostly consistent after keeping the raw-pair rotation.
- Remaining errors are concentrated around specific transition intervals, especially cases that should toggle bit1 but also show high-bit changes.
- A short prefix can be matched as Gray sequence with a constant `0x0002` XOR, but the whole capture still contains intermittent high-bit errors.

Likely causes to isolate next:

- LA15 / high-channel physical wiring or clock-adjacent coupling.
- External-clock sampling phase margin at 40MHz.
- PARLIO RX lane packing for high lanes under this board/profile.
- PC-side validation currently assumes exact natural non-inverted Gray channel order.

## Capture artifacts

Generated files are under:

```text
capture/la_prle_extp4_gray16_20260619/
```

Important files:

- `hb_gray16_40m_extneg_directblock_1mb_after_originfix.sr`
- `hb_gray16_40m_extneg_directblock_1mb_after_originfix.dsl`
- `hb_gray16_40m_extneg_directblock_1mb_pairidentity.sr`
- `hb_gray16_40m_extneg_directblock_1mb_pairidentity.dsl`

The `pairidentity` run was diagnostic only; final firmware keeps pair rotation.

## Next plan

1. Run `walking16` and low-frequency `gray16` with the TX testbench to derive the exact LA channel permutation and any inverted channel mask.
2. Re-test 40MHz after validating physical channels, especially LA15 and LA1.
3. Add a PC-side diagnostic option to report inferred bit permutation/XOR mask without treating it as product behavior.
4. Fix `flash-current` helper to rediscover the ROM serial port after re-enumeration instead of retrying the stale path.
