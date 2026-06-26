# GW1NZ-1 1:8 Gearbox Validation

Target device:

```text
Gowin GW1NZ-LV1QN48C6/I5
```

This directory is currently scoped to the first hardware bring-up step only:

```text
16 serial LA inputs
-> 16x 1:8 gearbox
-> 128-bit 50 MHz parallel gearbox output
```

No OSPI slave, token compression, FIFO-to-P4 path, SWD bridge, or JTAG bridge is
included in this step.

This burnable bring-up top uses an internal `counter16_400_source`; the 16
gearbox input lanes are driven by a 16-bit counter that increments on
`la_sample_clk`. This keeps the QN48 IO count small enough for implementation.
External 16ch LA inputs should be added back only after the board pin plan and
dual-purpose pin policy are fixed.

Hardware warning: a 16-bit fabric counter at 400 MHz is an aggressive path for
GW1NZ-1. Treat it as a bring-up pattern generator. If timing does not close,
replace it with a 50 MHz counter plus 8-phase/serializer pattern source or use
an external registered counter source.

## Does GW1NZ-1 Have Hard IDES/ISERDES?

The local DS841 GW1NZ datasheet shows IDES in the IO/DDR path and says the
GW1NZ IO logic supports SDR mode and generic DDR mode. It also says each IO has
input/output/tristate registers and IODELAY.

So the short answer is: yes, there is dedicated IO logic for IDES-style input
deserialization/DDR operation.

The exact primitive name, supported ratios, pin limitations, and instantiation
template still need UG289, Gowin Programmable IO User Guide. The DS841 note also
says pins `IOR6 A..J` of GW1NZ-1 do not support IO logic, so final pinout must
avoid placing gearbox inputs on IOs without IO logic.

For this first validation RTL, the gearbox is written in portable Verilog shift
register form. After UG289/Gowin EDA primitive syntax is confirmed, replace the
shift-register gearbox with the hard IDES primitive and compare captured output.

## Debug Output Format

Logical pins:

```text
gearbox_clk_50
gearbox_valid
gearbox_d[127:0]
```

After every 8 `la_sample_clk` cycles, the design has one byte for each input
channel. `gearbox_d[(ch*8)+:8]` is channel `ch`'s byte.

Bit order inside each byte is first sampled bit to MSB, last sampled bit to LSB
only if the input pattern is wired that way. The current RTL shifts as:

```text
new_byte = {old_byte[6:0], serial_in}
```

This means the first serial bit in an 8-bit group becomes bit 7, and the eighth
serial bit becomes bit 0.

## Clock Rule

A new 128-bit gearbox frame is produced every 8 `la_sample_clk` cycles. With a
400 MHz sample clock, the parallel frame rate is 50 MHz.

Current portable RTL generates `gearbox_clk_50` from the 400 MHz sample clock.
For final hardware timing closure, replace this with a Gowin PLL/CLKDIV/IO
register implementation.

```text
la_sample_clk = 400 MHz
gearbox_clk_50 = 50 MHz
```

## Build

Install Gowin EDA and run from this directory:

```powershell
gw_sh .\build\gw1nz_1_test.tcl
```

The Tcl script adds only:

- `src/gw1nz_1_test_top.v`
- `src/gearbox_16x1_to_16x8.v`
- `src/gearbox_debug_parallel_out.v`
- `constraints/pins_placeholder.cst`
- `constraints/timing.sdc`

## VCD to DSView DSL

Run the self-checking gearbox simulation:

```powershell
.\sim\run_gearbox_tb.ps1
```

On success it writes:

```text
sim/gearbox_tb.vcd
wave/gearbox_tb.sr
wave/gearbox_tb.dsl
```

The current testbench enables the internal 400 MHz `counter16` source and checks
that each 50 MHz gearbox frame reconstructs 8 consecutive 16-bit counter words.

Put successful simulation waveforms under `sim/` or pass an absolute VCD path,
then convert to the project `wave/` directory:

```powershell
python .\tools\vcd_to_dsl.py .\sim\gearbox_tb.vcd --force
```

This writes:

```text
wave/gearbox_tb.sr
wave/gearbox_tb.dsl
```

If the VCD timescale creates an impractically high sample rate, pass an explicit
rate or downsample factor:

```powershell
python .\tools\vcd_to_dsl.py .\sim\gearbox_tb.vcd --samplerate 100000000 --force
python .\tools\vcd_to_dsl.py .\sim\gearbox_tb.vcd --downsample 10 --force
```

## Still Needed

- UG289, Gowin Programmable IO User Guide, for hard IDES primitive syntax.
- UG842/UG843 pinout documents, to avoid pins without IO logic.
- Final QN48 pin assignment for `la_d[15:0]`, `dbg_d[8:0]`, `dbg_clk`,
  `dbg_oe`, `sys_clk`, `la_sample_clk`, and `overflow`.
