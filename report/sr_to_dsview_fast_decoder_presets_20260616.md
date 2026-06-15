# sr_to_dsview_fast decoder preset update

Date: 2026-06-16

## Goal

Commit `skill/sr_to_dsview_fast.py`, the helper used to convert sigrok `.sr` captures into DSView/HBView-friendly `.dsl` files.

## Changes

- Added embedded decoder preset support for SWD, SPI, I2C, UART, and JTAG.
- Added channel role mapping with `--map ROLE=CHANNEL`.
- Added decoder option overrides with `--decoder-option KEY=VALUE`.
- Added raw decoder/session JSON injection with `--decoder-json` and `--session-json`.
- Fixed the usage example path to `skill/sr_to_dsview_fast.py`.

## Validation

- `python3 -m py_compile skill/sr_to_dsview_fast.py`: pass
- `python3 skill/sr_to_dsview_fast.py --help`: pass

## Notes

The script is not marked executable in git; run it through Python:

```text
python3 skill/sr_to_dsview_fast.py capture.sr --decoder swd --map swclk=CH9 --map swdio=CH8 --force
```
