# hb-dslogic-capture

Headless DSLogic capture helper for ProbeBridge bring-up.

This tool links HBView/DSView's bundled `libsigrok4DSL` sources so it can use
the DSLogic U2Pro16 profile and firmware/FPGA resources that are not available
in the stock Homebrew `sigrok-cli`.

## Build

```sh
cmake -S skill/hb-dslogic-capture -B skill/hb-dslogic-capture/build
cmake --build skill/hb-dslogic-capture/build
```

## Usage

```sh
skill/hb-dslogic-capture/build/hb-dslogic-capture --scan
skill/capture_dslogic_u2pro16.py --samplerate 100MHz --samples 1000000 --channels 0-15 --out capture.sr
skill/capture_dslogic_u2pro16.py --samplerate 500MHz --samples 1000000 --channels 0-7 --out capture.sr
```

The C helper is a raw backend. Use `skill/capture_dslogic_u2pro16.py` for normal
captures; it writes both sigrok `.sr` and DSView `.dsl` files. Bare output names
are placed under `capture/` and receive a `ds_` prefix automatically.

By default capture selects the first detected device whose name contains
`DSLogic`. Use `--device-index N` to override that selection.

## Convert to DSView with decoder config

After capture, convert the `.sr` file to DSView native `.dsl` and embed decoder
configuration so HBView/DSView can create protocol decoders when the file is
opened:

```sh
python3 report/sr_to_dsview_fast.py capture.sr -o capture.dsl --force \
  --decoder swd --map swclk=CH9 --map swdio=CH8

python3 report/sr_to_dsview_fast.py capture.sr -o capture.dsl --force \
  --decoder spi --map clk=CH0 --map miso=CH1 --map mosi=CH2 --map cs=CH3 \
  --decoder-option cpol=0 --decoder-option cpha=0 --decoder-option wordsize=8

python3 report/sr_to_dsview_fast.py capture.sr -o capture.dsl --force \
  --decoder uart --map rxtx=CH10 --decoder-option baudrate=5000000
```

Supported built-in presets are `swd`, `spi`, `i2c`, `uart`, and `jtag`. For
non-standard stacks, pass `--decoder-json FILE` with raw HBView/DSView decoder
JSON; the script writes it into the `.dsl` `decoders` member unchanged.

Default HBView path:

```text
/Users/franklong/esp/HBView
```

Default firmware/FPGA resource path:

```text
/Users/franklong/esp/HBView/DSView/res
```
