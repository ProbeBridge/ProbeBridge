# LA Product Preflight Probe Naming Clarification

Date: 2026-06-21

## Goal

Clarify the CLI output around entropy handling in product PRLE capture.

The product path no longer runs an extra host-side preflight entropy probe before the real capture. That does not mean runtime MIX entropy selection is disabled.

## Change

Updated `code/hbprobe/tools/hbprobe_bulk.py` only.

- Renamed the skipped preflight log line from `entropy-probe:` to `preflight-entropy-probe:`.
- Changed the skipped reason to `preflight-entropy-probe-skipped`.
- Changed the product path selection log from `entropy-decision:` to `runtime-prle-decision:`.
- Changed the runtime reason from misleading `rle-useful` to `product-prle-runtime-mix`.
- Added JSON summary flags:
  - `preflight_entropy_probe_skipped: true`
  - `runtime_mix_entropy_enabled: true`
- Kept the legacy `probe_status` object for compatibility with existing scripts.

## Meaning

- Preflight entropy probe: a separate short capture before the real capture. This is skipped because it adds an extra start/stop/reset cycle and previously disturbed USB control flow.
- Runtime MIX entropy: the device-side product PRLE encoder still decides RAW/RLE behavior during the actual capture path.

No firmware path, encoder path, BitScrambler path, USB streaming path, or PRLE frame protocol was changed.

## Verification

`python3 -m py_compile code/hbprobe/tools/hbprobe_bulk.py` passed.
