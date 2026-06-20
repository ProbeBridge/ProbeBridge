# LA PRLE Runtime BitScrambler Channel Map Fix - 2026-06-20

## Background

The user observed that HBView/PRLE captures showed wrong channel order, for
example D0 around 70 Hz or D0/D3 not matching the known counter source. The
previous claim that logical/physical channel mapping was complete was not
trusted without verification.

## Constraint

The BitScrambler-to-PSRAM encoder path must not be repaired by rewriting payload
bytes before PSRAM storage. Channel order must be decided when the runtime
BitScrambler program is initialized, and the PC side should only use the channel
map returned by the device.

## Evidence

Baseline checks:

- Direct raw-buffer static path was correct with the existing wiring.
- PRLE 4-channel path before the final fix decoded as D0 ~= 125 kHz,
  D1 ~= 62.5 kHz for a 1 MHz counter16 source, meaning raw pair0 contained
  physical pair1.
- PRLE 16-channel path can decode correctly when the pair layout is interpreted
  consistently.

The failing case was therefore not the external wiring. It was the runtime PRLE
BitScrambler/pair interpretation boundary.

## Fix

Changed `code/hbprobe/main/hbprobe_la.c` only:

- Runtime PRLE BitScrambler mux generation now pre-rotates pair lanes by one
  pair so the stored raw group layout is logical pair0, pair1, etc.
- PRLE default mapping path now also builds the runtime BitScrambler program,
  instead of relying on the static program.
- `hbprobe_la_prle_direct_raw_pair()` now uses identity mapping when a runtime
  PRLE BitScrambler program is active, while keeping the legacy pair rotation
  for static BitScrambler captures.

No payload copy/reorder was added in the PSRAM writer or group-raw frame append
path.

## Verification

Build:

- `hbprobe_p4_macos.py build` passed.
- `hbprobe_p4_macos.py flash-current` passed.

Test source:

- PARLIO TX testbench: `counter16 1000000`, so expected frequencies are:
  D0 500 kHz, D1 250 kHz, D2 125 kHz, D3 62.5 kHz.

4-channel PRLE result:

- Command: `la-parlio-rle-psram-bench`, active channels 0..3, 5 MS/s.
- Overflow: raw=0, encode=0, psram=0.
- Decoded SR:
  - D0 ~= 499999 Hz
  - D1 ~= 249997 Hz
  - D2 ~= 125001 Hz
  - D3 ~= 62503 Hz

16-channel PRLE regression:

- Command: `la-parlio-rle-psram-bench`, active channels 0..15, 5 MS/s.
- Overflow: raw=0, encode=0, psram=0.
- Decoded SR:
  - D0 ~= 499994 Hz
  - D1 ~= 249997 Hz
  - D2 ~= 124996 Hz
  - D3 ~= 62498 Hz
  - Higher channels follow the expected counter16 divide-by-two pattern.

## Remaining Notes

The fix validates the CLI PRLE output and generated SR/DSL artifacts. HBView
should be retested against this firmware, but no HBView code was changed in this
patch.
