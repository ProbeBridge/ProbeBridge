# HBProbe Gate 6 Mac/P4 Product Path Validation

Date: 2026-06-27

## Scope

Gate 6 validates the full product LA chain with real external input on the current Mac bench:

```text
ESP32-P4 TX testbench
  -> ESP32-P4 PARLIO RX
  -> BitScrambler
  -> dual worker encoder
  -> DMA2D to PSRAM byte ring
  -> dual USB IN
  -> PC PRLE decode and counter16 validation
```

This is the Mac/P4 equivalent of the original Windows/RP2350 Gate 6. The RP2350 Windows bench is not connected in the current Mac environment.

No byte offset, bit rotation, pair rotation, sample discard, or other compensation was used.

## Product Validation Entry

Tool:

```text
code/hbprobe/tools/hb_la_product_validate.py
```

The wrapper was checked before use. It forces the formal product path:

- `hbprobe_bulk.py la-product-capture`
- `--stream-usb`
- `--stream-ep-count 2`
- `--prle-async-stream`
- `--validate-prle-continuity`
- no fake USB stream control
- no single-endpoint pass mode
- no offset/rotation/discard controls

`hbprobe_bulk.py` product governor starts the product firmware path through `REQ_LA_START`, not the synthetic PRLE benchmark start.

## Test Command

TX setup:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 1000000 --data-drive 1 --clk-drive 1
```

Product validation:

```sh
python3 code/hbprobe/tools/hb_la_product_validate.py \
  --sample-rate-hz 1000000 \
  --target-bytes 1048576 \
  --seconds 1.0 \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge neg \
  --counter-kind counter16 \
  --enabled-channels 0xffff \
  --raw-channels 0xffff \
  --psram-buffer-bytes 4194304 \
  --product-storage-bytes 4194304 \
  --stream-drain-seconds 2.0 \
  --async-depth 1 \
  --output-dir artifacts/gate6_mac/product_path_20260627 \
  --name counter16_1mhz_fullmap_dualep \
  --quiet
```

Artifacts:

- Summary: `artifacts/gate6_mac/product_path_20260627/counter16_1mhz_fullmap_dualep.summary.json`
- PRLE stream: `artifacts/gate6_mac/product_path_20260627/hb_counter16_1mhz_fullmap_dualep.prle`
- Sigrok output: `capture/hb_la_1000k_20260627_111242.sr`
- DSView DSL: `capture/hb_la_1000k_20260627_111242.dsl`

## Result

Status: PASS.

Top-level result:

- Result class: `streaming_live`
- Device last error: `0`
- Raw overflow: `0`
- Encode overflow: `0`
- PSRAM overflow: `0`
- USB stream last error: `0`
- Product input origin: valid, offset `0`

Input and encoder:

- Direct raw blocks completed/encoded: `33 / 33`
- PARLIO partial callback size min/max: `4032 / 4032` bytes
- Raw queue high watermark: `1 / 5`
- PRLE frames: `33`
- RLE frames: `0`
- group-raw frames: `33`
- Encoded raw bytes: `1064448`
- Written bytes: `1067120`
- Device observed bytes: `1387008`

Dual-worker timing:

- Worker0 blocks: `17`, avg/max total `588 / 959 us`
- Worker1 blocks: `16`, avg/max total `553 / 746 us`
- Encode avg/max: `142 / 238 us`
- DMA2D PSRAM avg/max: `102 / 434 us`
- Raw block msync avg/max: `6 / 11 us`

PSRAM and USB:

- PSRAM blocks finalized: `17`
- PSRAM frame splits: `15`
- USB blocks submitted/completed: `17 / 17`
- USB bytes submitted/completed: `1067120 / 1067120`
- USB claim/xfer/stale errors: `0 / 0 / 0`
- Device sequence ready/submit/complete: `0..16`, no missing, no duplicate, no error

Host stream:

- PRLE blocks received: `17`
- Bad headers: `0`
- Missing sequences: `0`
- Sorted sequence errors: `0`
- Duplicate sequences: `0`
- Invalid payload lengths: `0`
- Both USB IN endpoints received data:
  - `0x85`: 16 async completions, 1034752 bytes
  - `0x86`: 1 async completion, 32368 bytes

Host decode:

- Decoded frames: `33`
- Decoded samples: `532224`
- Frame sequence errors: `0`
- Counter continuity:
  - `ok=True`
  - checked samples: `531711`
  - bad samples: `0`
  - duplicate samples: `0`
  - jumps: `0`
  - transition mask: `0xffff`
- BER:
  - sample errors: `0`
  - bit errors: `0 / 8507392`
  - BER: `0`

## Notes

- This test intentionally uses `async_depth=1`. Earlier Windows runs showed multi-outstanding async receive could create host reassembly noise at low speed. Dual endpoints are still enabled and both endpoints received data.
- The product path resolved the device channel map as identity:
  - `valid_logical_mask=0xffff`
  - `raw_pair_mask=0xff`
  - `logical_to_physical=[0..15]`
- Throughput here is not the Gate 6 pass criterion; correctness and absence of overflow are. The measured device written rate was about `1.52 MB/s` for the 1MHz full-map all-raw run.

## Conclusion

The complete Mac/P4 product chain passes for real `1MHz counter16` input with all 16 physical channels enabled and forced raw:

```text
PARLIO RX -> BitScrambler -> encoder -> PSRAM -> dual USB IN -> PC PRLE validation
```

The result validates the current software/data path on this bench. It does not replace the later Windows/RP2350 validation or final product-PCB SI margin test.

## Next Gate

Gate 6 is complete for the current Mac/P4 bench. Wait for manual confirmation before entering Gate 7.
