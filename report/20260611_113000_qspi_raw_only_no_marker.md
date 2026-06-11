# QSPI Raw SCT Raw-Only No-Marker Test - 2026-06-11 11:30

## Reason

The previous firmware still produced about 810 us of SCK after reset. That waveform came from the `single_80mhz` baseline transaction, not from the raw SCT path.

The GPIO48 marker path was also confusing the external capture because marker-high windows could belong to non-target test branches.

## Change

Only `code/hbprobe/main/main.c` was changed.

- Disabled the `single_80mhz` baseline call in `app_main()`.
- Disabled the `sct128_80mhz` call in `app_main()`.
- Kept GPIO48 initialized low, but removed raw SCT marker toggling.
- The firmware now waits 1 second after init and then runs only `run_raw_ring_80mhz()`.
- Runtime status prints now show `marker=disabled`.

The old helper functions remain in the file for quick rollback/comparison, but they are not called.

## Current External Capture Method

- Trigger: CH3 / GPIO32 / SCK
- GPIO48 marker: intentionally disabled
- Expected: no reset-time 810 us baseline waveform from `single_80mhz`

## Build And Flash

Build succeeded.

Flash to ESP32-P4 on `COM23` succeeded.

## Interpretation

If CH3 still triggers after this firmware:

- The waveform is from the raw SCT attempt.

If CH3 does not trigger:

- The remaining issue is inside raw SCT startup/configuration, most likely CONF-buffer DMA/BM-table handling rather than the previous marker or baseline capture ambiguity.

