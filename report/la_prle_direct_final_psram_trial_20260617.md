# LA PRLE Direct-Final PSRAM Trial - 2026-06-17

## Base

- Base commit: `9899afa la: append group raw frames directly to staging`
- Purpose: test whether all-RAW group-major frames should bypass staging and write directly into the final 65024-byte PSRAM USB block.

## Trial Implementation

The experiment added a direct-final block mode:

- all-RAW group-major frames wrote the 48-byte frame header and raw payload directly into `s_prle_psram`
- finalization wrote the 64-byte block header, zeroed padding, cache-synced the final USB block, marked it READY, and submitted USB from the encode task
- mixed pair-RLE path was intended to keep using the existing staging/writer path

The code was tested and then reverted because it regressed the 40MHz hot path.

## Result

Command output:

- `capture/prle_group_raw_direct_final_20260617/mixed_40m_external.log`

40MHz, 16ch, direct-internal-pair, 1MiB target:

| Metric | Direct staging baseline | Direct-final trial |
|---|---:|---:|
| raw_overflow | 229 | 228 |
| encode_overflow | 0 | 0 |
| psram_overflow | 2 | 0 |
| frames | 9 | 9 |
| pair encode avg/max | 173 / 338 us | 229 / 501 us |
| append avg/max | 1207 / 3373 us | 1553 / 4520 us |
| stage copy avg/max | 107 / 532 us | 447 / 2115 us |
| stage finalize avg/max | 692 / 2077 us | 1014 / 2451 us |
| psram writer avg/max | 229 / 858 us | 0 / 0 us |
| usb submit avg/max | 55 / 190 us | 268 / 721 us |
| total avg/max | 1785 / 4186 us | 2087 / 5383 us |

## Interpretation

Direct-final removed the asynchronous PSRAM writer, but that pushed too much work into the encode task:

- CPU memcpy to the final PSRAM block was slower than the previous staging copy path.
- Cache sync and USB submit moved from the writer/completion side into the encode-side finalize path.
- The encode task remained far above the 40MHz block interval of about 404us.

So direct-final PSRAM write is not a good product path in this form.

## Decision

- Failed direct-final firmware code was reverted.
- The board was reflashed back to the last committed direct-staging firmware.
- No product code change is committed for this trial.

## Next Recommendation

Keep `9899afa` as the current baseline. The next useful optimization should not move USB/cache-sync work into the encoder. Better options:

1. Add a descriptor-only writer path: encoder writes/copies minimally, writer task handles cache sync and USB submit asynchronously.
2. Increase/retune staging depth if internal RAM budget allows, to avoid stage acquire stalls.
3. For high-entropy all-RAW 40MHz, route to bounded raw-buffer capture instead of PRLE streaming, because USB cannot carry 80MB/s continuously.
