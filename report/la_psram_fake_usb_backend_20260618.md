# LA PRLE PSRAM Fake USB Backend Test - 2026-06-18

## Scope

This run validates the LA backend path:

PARLIO RX -> BitScrambler payload -> direct internal PRLE block encode -> PRLE PSRAM blocks -> USB stream task consumer.

The USB stream can now run in `fake_complete` mode: finalized PRLE PSRAM blocks are consumed by the same stream state machine and immediately marked complete/free, but no EP IN transfer is submitted. This isolates producer/encoder/PSRAM behavior from host USB bandwidth.

## Code Changes

- `code/hbprobe/main/hbprobe_la.c`
  - Added `s_prle_usb_stream_fake`.
  - Extended PRLE USB stream start request: `wValue bit15` enables fake-complete mode.
  - Fake mode uses the normal PRLE PSRAM block states: `READY -> IN_FLIGHT -> FREE`.
  - Added PRLE direct-path markers:
    - CH0 / GPIO26: PARLIO partial callback block queue path.
    - CH1 / GPIO27: direct block encode worker active.
    - CH2 / GPIO32: PSRAM block header/final cache sync.
    - CH3 / GPIO33: USB stream submit/fake-complete.
    - CH4 / GPIO48: LA start trigger/window.
  - Fixed PRLE direct path to drive GPIO48 start trigger; captures should use `CH4=r`.
- `code/hbprobe/tools/hbprobe_bulk.py`
  - Added `--fake-usb-stream` for `la-parlio-rle-psram-bench`.
  - Fake mode waits for firmware-side ready/inflight blocks to drain instead of reading bulk IN.

## Pin/Capture Setup

- External pattern: `counter8clk`.
- Connected loopback: 8 data + clock into current J1 loopback profile.
- LA marker channels:
  - CH0 = GPIO26
  - CH1 = GPIO27
  - CH2 = GPIO32
  - CH3 = GPIO33
  - CH4 = GPIO48
- Correct trigger: `CH4=r`.

## Key Test Commands

Pattern start example:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 15000000
```

Stable long fake-stream run:

```text
python code\hbprobe\tools\hbprobe_bulk.py la-parlio-rle-psram-bench --mode direct-internal-block --rx-clock external --rx-clk-gpio 36 --rx-sample-edge pos --sample-rate-hz 15000000 --active-channels 16 --seconds 5 --payload-bytes 193920 --psram-buffer-bytes 8388608 --fake-usb-stream --stream-ep-count 2 --timeout-ms 5000 --quiet
```

Marker capture:

```text
python skill\capture_h750_swd.py --name la_prle_fake_15m_marker_ch4trig --output-dir capture\la_psram_fake_usb_20260618 --samplerate 200MHz --duration-sec 1 --threshold 1.4-1.4 --capture-ratio 1 --channels CH0,CH1,CH2,CH3,CH4 --trigger CH4=r --stimulus "<15MHz pattern + PRLE fake-stream command>" --capture-timeout 180 --no-dsl-decoder
```

## Results

| Case | Duration | Result | Notes |
|---|---:|---|---|
| 10MHz x16 | 1s | PASS | no raw/encode/PSRAM overflow |
| 20MHz x16 | 1s | PASS | no overflow in short window |
| 25MHz x16 | 1s | PASS | no overflow in short window, but near/over sustained encode budget |
| 30MHz x16 | 1s | FAIL | raw queue overflow |
| 40MHz x16 | 1s | FAIL | raw queue overflow |
| 18MHz x16 | 3s | PASS | no raw/encode/PSRAM overflow |
| 20MHz x16 | 3s | FAIL | raw queue overflow over time |
| 15MHz x16 | 5s | PASS | no raw/encode/PSRAM overflow |

Latest CH4-triggered 15MHz x16 5s run:

- Observed input: `150,389,945` bytes, about `29.021 MB/s`.
- Encoded raw input: `149,997,120` bytes, about `28.945 MB/s`.
- Written PRLE payload: `38,455,986` bytes, about `7.421 MB/s`.
- Finalized PSRAM blocks: `4641`.
- Fake USB stream submit/complete: `4641 / 4641`.
- Fake USB completed bytes: `301,776,384`, about `58.348 MB/s`.
- Overflow counters: raw `0`, encode `0`, PSRAM `0`, late callback `0`.
- Queue high watermark: `3 / 6`.
- Encode average/max: `718 / 2387 us`.
- PSRAM sync average/max: `27 / 216 us`.
- Total block average/max: `769 / 2498 us`.

## Evidence Files

These files are in the workspace and are ignored by git via `capture/`:

- `capture\la_psram_fake_usb_20260618\sweep_summary.txt`
- `capture\la_psram_fake_usb_20260618\active16_15mhz_5s.log`
- `capture\la_psram_fake_usb_20260618\active16_18mhz_3s.log`
- `capture\la_psram_fake_usb_20260618\active16_20mhz_3s.log`
- `capture\la_psram_fake_usb_20260618\active16_25mhz_1s.log`
- `capture\la_psram_fake_usb_20260618\active16_30mhz_1s.log`
- `capture\la_psram_fake_usb_20260618\active16_40mhz_1s.log`
- `capture\la_psram_fake_usb_20260618\la_prle_fake_15m_marker_ch4trig_20260618_113337.sr`
- `capture\la_psram_fake_usb_20260618\la_prle_fake_15m_marker_ch4trig_20260618_113337.dsl`

The CH4-triggered capture reported:

- CH4 edges: 1 rising edge at capture start.
- CH0 edges: 15942 callback marker edges.
- CH1/CH2/CH3 edges: 456 each in the 1s capture window.

## Conclusion

Fake USB stream consumption is not the current bottleneck. It can drain PRLE PSRAM blocks faster than the tested producer path.

The current bottleneck is direct-block encode throughput. At the present implementation and 8-data-loopback test pattern:

- Sustained stable region is about `18MHz x16` for a 3s window and `15MHz x16` for a 5s window.
- `20MHz x16` can pass a 1s burst but overflows over a 3s run.
- `30MHz/40MHz x16` overflows quickly.

Next optimization should target the encode side, especially reducing per-block PRLE/RLE work or adding a lower-cost raw-block fallback policy when queue depth rises.
