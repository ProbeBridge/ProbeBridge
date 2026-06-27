# HBProbe Gate 5 Mac/P4 Frequency Ramp

Date: 2026-06-27

## Scope

Gate 5 frequency-ramp validation was run on the current Mac bench:

```text
ESP32-P4 TX testbench -> ESP32-P4 HBProbe PARLIO RX
```

This is not the Windows/RP2350 bench from the original gated plan. The Mac bench still uses the older P4 TX hardware, with external RX clock on GPIO16. The TX changes data on the rising edge; RX samples on the negative edge.

No byte offset, bit rotation, pair rotation, sample discard, or other compensation was used.

## Test Matrix

Common settings:

- Pattern: `counter16`
- TX drive: data=1, clk=1
- RX clock: external
- RX clock GPIO: 16
- RX sample edge: negative
- Raw/BitScrambler sample count: 65536 samples
- Submit-debug blocks: 4 full raw blocks, except 1MHz uses the existing 8-block wrap verification from Gate 4

| Frequency | PARLIO raw | BitScrambler | Product submit-debug |
| --- | --- | --- | --- |
| 1 MHz | PASS | PASS | PASS, 8 blocks, includes raw ring `4->0` wrap |
| 10 MHz | PASS | PASS | PASS |
| 20 MHz | PASS | PASS | PASS |
| 40 MHz | PASS | PASS | PASS |

## Result Details

PARLIO raw-only:

| Frequency | Samples | Counter bad edges | Callback bytes | Raw-block boundary |
| --- | ---: | ---: | --- | --- |
| 1 MHz | 65536 | 0 / 65535 | 4032 / 4032 | PASS |
| 10 MHz | 65536 | 0 / 65535 | 4032 / 4032 | PASS |
| 20 MHz | 65536 | 0 / 65535 | 4032 / 4032 | PASS |
| 40 MHz | 65536 | 0 / 65535 | 4032 / 4032 | PASS |

PARLIO RX -> BitScrambler:

| Frequency | Samples | Counter bad samples | Map check | Callback bytes | Raw-block boundary |
| --- | ---: | ---: | --- | --- | --- |
| 1 MHz | 65536 | 0 / 65536 | PASS | 4032 / 4032 | PASS |
| 10 MHz | 65536 | 0 / 65536 | PASS | 4032 / 4032 | PASS |
| 20 MHz | 65536 | 0 / 65536 | PASS | 4032 / 4032 | PASS |
| 40 MHz | 65536 | 0 / 65536 | PASS | 4032 / 4032 | PASS |

Product post-warmup submit-debug:

| Frequency | Captured blocks | Natural decode | Boundary check | Raw block sequence |
| --- | ---: | --- | --- | --- |
| 1 MHz | 8 / 8 | PASS | PASS | `0,1,2,3,4,0,1,2` |
| 10 MHz | 4 / 4 | PASS | PASS | `0,1,2,3` |
| 20 MHz | 4 / 4 | PASS | PASS | `0,1,2,3` |
| 40 MHz | 4 / 4 | PASS | PASS | `0,1,2,3` |

## Commands

10MHz:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 10000000 --data-drive 1 --clk-drive 1

python3 code/hbprobe/tools/hb_la_parlio_raw_debug.py \
  --sample-rate-hz 10000000 --samples 65536 --pinmap macos \
  --rx-clk-gpio 16 --rx-sample-edge neg --pattern counter16 \
  --discard-samples 0 \
  --raw-output artifacts/gate5_mac/frequency_ramp_20260627/raw_counter16_10mhz.raw \
  --json-output artifacts/gate5_mac/frequency_ramp_20260627/raw_counter16_10mhz.json

python3 code/hbprobe/tools/hb_la_bs_verify.py \
  --sample-rate-hz 10000000 --frequency-hz 10000000 --samples 65536 \
  --pinmap macos --rx-clk-gpio 16 --rx-sample-edge neg \
  --enabled-mask 0xffff --raw-mask 0xffff \
  --pattern counter16 --tx-pattern none --discard-samples 0 \
  --raw-output artifacts/gate5_mac/frequency_ramp_20260627/bs_counter16_10mhz.raw \
  --json-output artifacts/gate5_mac/frequency_ramp_20260627/bs_counter16_10mhz.json

python3 code/hbprobe/tools/hb_la_submit_debug.py \
  --sample-rate-hz 10000000 --rx-clock external \
  --rx-clk-gpio 16 --rx-sample-edge neg \
  --blocks 4 --bytes-per-block 32256 \
  --raw-output artifacts/gate5_mac/frequency_ramp_20260627/submit_counter16_10mhz.raw \
  --json-output artifacts/gate5_mac/frequency_ramp_20260627/submit_counter16_10mhz.json
```

20MHz:

```sh
python3 skill/hbprobe-p4-macos-workflow/scripts/hbprobe_p4_macos.py \
  tb-pattern counter16 --frequency-hz 20000000 --data-drive 1 --clk-drive 1

python3 code/hbprobe/tools/hb_la_parlio_raw_debug.py \
  --sample-rate-hz 20000000 --samples 65536 --pinmap macos \
  --rx-clk-gpio 16 --rx-sample-edge neg --pattern counter16 \
  --discard-samples 0 \
  --raw-output artifacts/gate5_mac/frequency_ramp_20260627/raw_counter16_20mhz.raw \
  --json-output artifacts/gate5_mac/frequency_ramp_20260627/raw_counter16_20mhz.json

python3 code/hbprobe/tools/hb_la_bs_verify.py \
  --sample-rate-hz 20000000 --frequency-hz 20000000 --samples 65536 \
  --pinmap macos --rx-clk-gpio 16 --rx-sample-edge neg \
  --enabled-mask 0xffff --raw-mask 0xffff \
  --pattern counter16 --tx-pattern none --discard-samples 0 \
  --raw-output artifacts/gate5_mac/frequency_ramp_20260627/bs_counter16_20mhz.raw \
  --json-output artifacts/gate5_mac/frequency_ramp_20260627/bs_counter16_20mhz.json

python3 code/hbprobe/tools/hb_la_submit_debug.py \
  --sample-rate-hz 20000000 --rx-clock external \
  --rx-clk-gpio 16 --rx-sample-edge neg \
  --blocks 4 --bytes-per-block 32256 \
  --raw-output artifacts/gate5_mac/frequency_ramp_20260627/submit_counter16_20mhz.raw \
  --json-output artifacts/gate5_mac/frequency_ramp_20260627/submit_counter16_20mhz.json
```

1MHz and 40MHz were already run and recorded in:

- `report/hbprobe_gate2_parlio_rx_only_20260627.md`
- `report/hbprobe_gate3_bitscrambler_verify_20260627.md`
- `report/hbprobe_gate4_submit_debug_wrap_20260627.md`

## Conclusion

On the current Mac/P4 bench, the input path is functionally correct across 1, 10, 20, and 40MHz for `counter16`:

```text
PARLIO RX -> BitScrambler -> product post-warmup submitted raw blocks
```

The result is a software/data-path validation on the current bench. It does not replace final SI margin validation on the future product PCB or Windows/RP2350 setup.

## Next Gate

Gate 5 is complete. Wait for manual confirmation before entering Gate 6.
