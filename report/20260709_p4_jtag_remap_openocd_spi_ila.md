# 2026-07-09 P4 JTAG remap and FPGA SPI ILA bring-up

## Scope

This report records the ESP32-P4 hbprobe pin remap, OpenOCD FPGA SRAM
configuration retry, and the remaining SPI register bridge issue.

## Pin map used

- JTAG TCK: ESP32-P4 IO32
- JTAG TMS: ESP32-P4 IO27
- JTAG TDI: ESP32-P4 IO26
- JTAG TDO: ESP32-P4 IO23
- FPGA SPI CS: ESP32-P4 IO48
- FPGA SPI SCK: ESP32-P4 IO47
- FPGA SPI DQ0/MOSI: ESP32-P4 IO46
- FPGA SPI DQ1/MISO: ESP32-P4 IO36
- FPGA SPI IRQ: ESP32-P4 IO33

SWD marker/stage outputs were disabled because the previous IO32/IO33 mapping
conflicted with the new JTAG/IRQ assignment.

## Firmware result

`code/hbprobe` builds with the new pin map. The P4 was flashed during bring-up
before the successful OpenOCD retry.

## OpenOCD SRAM configuration result

After the board wiring error was fixed, the OpenOCD SRAM configuration retry
passed using:

```powershell
openocd -s G:/daplink_hs/openocd-hb/install/share/openocd/scripts `
  -f interface/cmsis-dap.cfg `
  -c "transport select jtag" `
  -c "adapter speed 1000" `
  -f fpga/gowin_gw1n.cfg `
  -c "init; scan_chain; pld load 0 integration/global_oversample_capture_verify_20260708/impl/pnr/fpga_spi_ila_sys_lq144.fs; shutdown"
```

Observed result:

- JTAG IDCODE: `0x1100381b`
- Transfer size: `221368 bytes`
- Final user code: `0x0000f6f0`
- Final SRAM status: `0x0001f020`
- DONE/READY/POR: all asserted as expected

This confirms the P4 JTAG remap and the current FPGA programming path.

## SPI register bridge status

After SRAM configuration, the P4 SPI tool sees the expected P4 pin map:

- CS `IO48`
- SCK `IO47`
- DQ0 `IO46`
- DQ1 `IO36`
- IRQ `IO33`

SPI reads at both 1 MHz and 100 kHz returned `0xee` instead of the expected
register values, while IRQ toggled on each transaction. Raw transfers also
returned a structured `0xee` response.

Interpretation:

- FPGA SPI slave side is seeing CS/SCK/MOSI and issuing IRQ activity.
- MISO is not simply floating.
- The response matches the no-ack path from the sys clock domain in
  `spi_reg_bridge.v`.

Most likely remaining issue:

- `osc_20m` / `sys_clk` is not running or not connected to the expected FPGA pin.
- Current top-level expects `osc_20m` on FPGA pin 56.

Next recommended check:

- Verify the 20 MHz clock on FPGA pin 56.
- If only the SPI wires need to be isolated, build a temporary SPI-only test
  image that does not require the `osc_20m` sys clock domain.

## Follow-up result: internal OSC SPI ILA build

The FPGA SPI ILA top was updated to use the GW1N-4B internal `OSC` primitive for
the debug/sys clock. The build no longer depends on external `osc_20m` at FPGA
pin 56.

OpenOCD SRAM configuration passed again:

- JTAG IDCODE: `0x1100381b`
- Final user code: `0x00002e1d`
- Final SRAM status: `0x0001f020`
- DONE/READY/POR: asserted

P4 SPI register access then passed:

- `read 0x00 -> 0xa6`
- `read 0x01 -> 0x10`
- `read 0x02 -> 0x5a`
- `write 0x02 = 0x3c`
- `read 0x02 -> 0x3c`

Online FPGA ILA capture/export is implemented in:

```text
code/hbprobe/tools/hbprobe_fpga_spi.py
```

Two board captures were generated locally:

- `code/hbprobe/capture/fpga_spi_ila_internal_osc_20260709_1131.vcd`
- `code/hbprobe/capture/fpga_spi_ila_internal_osc_20260709_1131.sr`
- `code/hbprobe/capture/fpga_spi_ila_internal_osc_20260709_1131.dsl`
- `code/hbprobe/capture/fpga_spi_ila_bus_rd_trigger_20260709_1131.vcd`
- `code/hbprobe/capture/fpga_spi_ila_bus_rd_trigger_20260709_1131.sr`
- `code/hbprobe/capture/fpga_spi_ila_bus_rd_trigger_20260709_1131.dsl`

The same evidence files are mirrored into the tracked report artifact directory:

```text
report/artifacts/20260709_spi_ila/
```

The second capture used an internal trigger, not force-trigger:

```text
trigger-mask  = 0x00020000
trigger-value = 0x00020000
trigger word  = 0xc3120120
bus_rd_en     = 1
force         = 0
```

`sigrok-cli` opened the generated `.sr` file as a 21 MHz, 32-channel,
512-sample capture with 4-byte logic units.
