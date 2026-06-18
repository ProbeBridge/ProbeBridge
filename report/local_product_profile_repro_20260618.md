# Local product profile reproduction - 2026-06-18

## Scope

This run reproduced the recent LA PRLE direct-internal-block result on this Mac using the local product/old wiring profile.
It also explains why the first attempt failed even though the code and chip were the same.

Base commits involved:

- Current main under test: `6629f27 Add LA quad word RLE benchmark`
- Historical baseline to reproduce: `b76e74a Optimize LA PRLE encode-first pipeline`

Pin/profile changes in this worktree:

- `HBPROBE_LA_PIN_PROFILE` switched back to `HBPROBE_LA_PIN_PROFILE_PRODUCT_16CH`.
- Product/profile marker GPIOs moved away from the LA/pattern/USB/strap pins to GPIO0/GPIO1/GPIO10/GPIO18/GPIO19.
- Product/profile LA wiring remains:
  - data inputs: GPIO39..50, GPIO52..54, GPIO11
  - external RX clock input: GPIO16
  - pattern TX clock output: GPIO17
  - pattern outputs: GPIO26, GPIO27, GPIO28, GPIO29, GPIO30, GPIO31, GPIO32, GPIO33, GPIO20, GPIO21, GPIO22, GPIO6, GPIO13, GPIO14, GPIO15, GPIO12

## Why `sdkconfig` differed after pull

`code/hbprobe/sdkconfig` is a generated local build configuration file. It is ignored by git:

```text
code/hbprobe/.gitignore:4:sdkconfig code/hbprobe/sdkconfig
```

Only `code/hbprobe/sdkconfig.defaults` is tracked:

```text
code/hbprobe/sdkconfig.defaults
```

Therefore `git pull` updates `sdkconfig.defaults`, but it does not overwrite the existing local `sdkconfig`.
ESP-IDF then continues building from the local generated `sdkconfig`; defaults are not a force overlay over an existing configured value.

This Mac had a stale local `sdkconfig` with external BSS disabled:

```text
# CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY is not set
```

The other machine generated or kept the intended setting:

```text
CONFIG_ESP_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
```

That single generated-config difference changed where large `EXT_RAM_BSS_ATTR` PRLE buffers were linked.

## Memory Layout Evidence

Before fixing local `sdkconfig`, current HEAD placed large PRLE static buffers in internal DRAM around `0x4ff...`, consuming the internal DMA heap and leaving only about a 32KB largest block. That made `direct-internal-block` setup fail before capture.

After enabling external BSS in local `sdkconfig`, the rebuilt ELF places the large PRLE buffers in PSRAM:

```text
48000000 00010000 b s_prle_static_output_stages
48010000 00008000 b s_prle_static_frame
48018000 0002f580 b s_prle_static_direct_payload
```

Fresh idle status after the corrected build:

- `internal_free_bytes`: about `369092`
- `internal_largest_free_block`: about `303104`
- `psram_largest_free_block`: about `33030144`

This matches the successful historical memory condition and removes the internal DMA allocation failure.

## b76e74a Cross-check

A temporary worktree at `b76e74a` was built with only the local pin/profile patch. The same benchmark was run with the local RX clock GPIO changed from the old report's GPIO36 to GPIO16.

Command shape:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-hw-pattern-start --hw-kind counter8clk --base-hz 40000000 --timeout-ms 10000
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --rx-clock external \
  --rx-clk-gpio 16 \
  --rx-sample-edge pos \
  --sample-rate-hz 40000000 \
  --active-channels 16 \
  --seconds 3 \
  --payload-bytes 193920 \
  --psram-buffer-bytes 8388608 \
  --fake-usb-stream \
  --stream-ep-count 2 \
  --no-active-status-poll \
  --timeout-ms 12000
```

Result at `b76e74a` plus pin patch:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `direct_completed_blocks=7355`
- `direct_encoded_blocks=7355`
- `direct_block_alloc_fail_count=0`
- `encoded_rate=72.764 MB/s`
- fake 2-EP USB completed `478251520` bytes, about `135.156 MB/s`

This confirmed that the wiring/profile-only change can reproduce the historical result.

## Current HEAD Retest After `sdkconfig` Fix

Current HEAD (`6629f27-dirty`, product profile pins) was rebuilt and flashed after fixing local `sdkconfig`.

Build:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py build
```

Result: passed.

Flash:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py flash-current
```

Result: passed.

The same benchmark command then succeeded:

- `raw_overflow=0`
- `encode_overflow=0`
- `psram_overflow=0`
- `late_callback_count=0`
- `direct_edata_out_of_range_count=0`
- `direct_completed_blocks=7355`
- `direct_encoded_blocks=7355`
- `direct_block_alloc_fail_count=0`
- `raw_queue_high_watermark=4/5`
- `direct_block_worker0_blocks=3678`
- `direct_block_worker1_blocks=3677`
- `direct_block_worker0_queue_high_watermark=2`
- `direct_block_worker1_queue_high_watermark=2`
- `encoded_rate=72.764 MB/s`
- `written_rate=18.650 MB/s`
- fake 2-EP USB completed `478251520` bytes, about `135.260 MB/s`
- `internal_largest_free_block=303104` after stop

Logs:

- `capture/b76e74a_pin_repro_20260618/prle_40m_direct_internal_block.log`
- `capture/current_sdkconfig_fix_repro_20260618/prle_40m_direct_internal_block.log`

## Conclusion

The failed first attempt was not caused by pin changes and was not a PC command mismatch.

Root cause:

- the local generated `code/hbprobe/sdkconfig` was stale and ignored by git;
- it had external BSS disabled;
- large PRLE static buffers were linked into internal DRAM instead of PSRAM;
- the internal DMA heap then could not provide the large contiguous direct-internal benchmark payload.

After restoring:

```text
CONFIG_ESP_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
```

both the historical `b76e74a` result and current HEAD result reproduce on this Mac with the local product/old wiring profile.

## Follow-up

The macOS HBProbe workflow now checks the generated `sdkconfig` before `build` and `flash-current`.
If either external-BSS setting is missing, it stops before building and reports that PRLE static buffers must live in PSRAM.

Changed workflow file:

- `skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py`

This guard is intentionally read-only: it does not edit `sdkconfig`, but it prevents flashing a firmware image with the wrong memory layout.
