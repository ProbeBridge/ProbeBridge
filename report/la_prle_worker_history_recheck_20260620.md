# LA PRLE Worker History Recheck - 2026-06-20

## Goal

Recheck whether the previously validated 40 MHz PRLE encoder-worker path was
broken by later changes. The specific concern was that the 2026-06-19 result
showed 14ch MIX mode could run from BitScrambler through PRLE encode into PSRAM
or USB, while a later HBView run showed only about 0.64 s of 40 MHz 4ch data.

## History Reviewed

Relevant commits:

- `d3ed62e la: measure 40mhz prle mix channel limit`
- `5b80a43 la: add adversarial 40mhz mix limit test`
- `ffc7b1b la: gate prle mix default by capture rate`
- `faf0e85 la: resolve prle channel map on device`
- `ced22bb la: recover stale prle usb stream before start`

Relevant reports:

- `report/la_40mhz_mix_active_channel_limit_20260619.md`
- `report/la_40mhz_adversarial_mix_limit_20260619.md`
- `report/la_prle_mix_mode_threshold_20260619.md`
- `report/la_prle_usb_stream_variable_blocks_20260619.md`

The PRLE worker compile-time switches in current `hbprobe_la.c` still match the
known-good worker path:

- `HBPROBE_LA_PRLE_ENCODER_OWNED_DMA2D = 1`
- `HBPROBE_LA_PRLE_BLOCK_WRITER_OWNED_BLOCKS = 1`
- `HBPROBE_LA_PRLE_ZC_BLOCK_BYTES = 32256`
- `HBPROBE_LA_PRLE_ZC_DIRECT_BLOCK_TARGET_COUNT = 5`

The 2026-06-19 USB variable-block report explicitly says writer-owned 65KB
coalescing was measured and rejected because it caused raw/PSRAM overflow. That
path should not be used as a quick fix for the current HBView symptom.

## Reproduction

The TX testbench was explicitly set to the same source used in the successful
history:

```bash
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 40000000
```

Then current firmware was tested with:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --payload-bytes 193536 \
  --sample-rate 40000000 \
  --active-channels 4 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes 8388608 \
  --psram-buffer-bytes 31457280 \
  --fake-usb-stream --stream-ep-count 2 \
  --stream-drain-seconds 1 --timeout-ms 10000 \
  --quiet --no-active-status-poll
```

and:

```bash
python3 code/hbprobe/tools/hbprobe_bulk.py la-parlio-rle-psram-bench \
  --mode direct-internal-block \
  --payload-bytes 193536 \
  --sample-rate 40000000 \
  --active-channels 14 \
  --rx-clock external --rx-clk-gpio 16 --rx-sample-edge neg \
  --target-bytes 24000000 \
  --psram-buffer-bytes 31457280 \
  --fake-usb-stream --stream-ep-count 2 \
  --stream-drain-seconds 1 --timeout-ms 10000 \
  --quiet --no-active-status-poll
```

The 4ch test was also repeated with the newer physical-channel configuration:

```bash
--active-channels 4 --enabled-channels 0x000f
```

## Results

| Case | raw ovf | encode ovf | psram ovf | queue high | frames | RLE frames | RAW frames | total avg/max | ratio x1000 |
| --- | ---: | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 4ch static active-channels | 0 | 0 | 0 | 2/5 | 260 | 260 | 0 | 173/720 us | 350608 |
| 4ch runtime enabled mask | 0 | 0 | 0 | 2/5 | 260 | 260 | 0 | 173/766 us | 350608 |
| 14ch static active-channels | 0 | 0 | 0 | 4/5 | 744 | 744 | 744 | 573/1474 us | 3314 |

These match the 2026-06-19 `counter16` history. The current code still supports
the known-good 40 MHz counter16 MIX worker path. The encoder worker was not
obviously broken by the later channel-map or stream-cleanup changes.

The 2026-06-19 adversarial test remains important:

- 14ch MIX failed on the longer adversarial `advmix16` run.
- 12ch MIX was low-margin but passed.
- Product default should not enable 40 MHz MIX broadly; it should force RAW
  unless the user explicitly opts into MIX for suitable waveforms.

## Interpretation

The HBView 40 MHz 4ch run that saved only about 0.64 s is not explained by an
encoder-worker regression. When the input is the validated `counter16` waveform,
4ch MIX compresses to 92-byte frames and does not hit overflow.

The likely causes are:

1. The TX source was not the same `counter16 40MHz` pattern during the HBView
   run, or the selected physical channels were not the low-entropy channels.
2. HBView/product policy allowed MIX at 40 MHz in a situation where the input
   was higher entropy, so the output consumed PSRAM much faster.
3. The UI estimate of expected depth is still too optimistic because it assumes
   a typical MIX compression ratio instead of using the actual measured frame
   ratio/status.

One secondary issue observed during repeated CLI runs: `--fake-usb-stream` can
leave `usb_stream_active=1` in status, causing the next immediate PRLE start to
hit a USB pipe error. `la-reset` clears it. This is a diagnostic-mode cleanup
issue and should be handled separately; it is not the 14ch encoder regression.

## Next Recommendation

1. Keep the encoder worker path unchanged.
2. Fix HBView/product policy so 40 MHz defaults to RAW unless the user explicitly
   opts into MIX and the UI warns about the risk.
3. Show actual captured duration from PRLE status:
   `raw_bytes_encoded / (sample_rate_hz * 2)` for the 16-bit capture stream, and
   show actual compression ratio after capture.
4. If HBView needs long 40 MHz 4ch capture by default, force RAW or require a
   low-entropy preview/probe before allowing MIX.
5. Fix the diagnostic fake-stream cleanup path so repeated bench commands do not
   require a manual `la-reset`.
