# Gowin FPGA Selection Notes

## Recommendation

Use `GW1N-LV9QN88C6/I5` for the LA front-end board.

Given the quoted prices:

- `GW1N-LV9QN88`: about 15 CNY
- `GW1NR-9`: about 17 CNY

`GW1N-LV9QN88C6/I5` is the better fit. The current architecture uses ESP32-P4 PSRAM as the capture buffer, so the integrated PSRAM/SDRAM-oriented NR family is not needed. The cheaper GW1N-9 gives the same useful FPGA class for this design: more LUT/BRAM headroom than GW1N-4, QN88 pin count, hard IO logic/gearbox support, PLL, Flash, and normal Gowin toolchain support.

## IO Budget

Estimated final IO demand:

- 16 LA serial inputs
- 20 MHz crystal input
- OSPI DDR slave to ESP32-P4: CLK, CS, DQS/RWDS if used, DQ[7:0], optional reset/status
- SPI slave control/config
- SWD/JTAG bridge pins
- JTAG programming pins kept dedicated
- MODE pins kept strap-only
- A few debug/status/test pins

This is too tight for 40-41 IO QN48-class parts. QN88-class parts are the practical minimum.

## Candidate Summary

- `GW1N-LV9QN88C6/I5`: recommended. 71 user IO in QN88, 8640 LUT4, 468 Kbit BSRAM, 2 PLLs, 20 multipliers.
- `GW1NR-9 QN88`: not recommended at current price. More expensive, and the NR-specific integrated memory angle does not help if P4 PSRAM is the real buffer.
- `GW1N-LV4QN88C6/I5`: viable low-cost target if its price is clearly lower than GW1N-9. It has the same practical QN88 user IO class, 4608 LUT4, 180 Kbit BSRAM, and 2 PLLs. This is enough if OSPI DDR slave is transmit-only and the SPI slave is reused as the LA control and SWD/JTAG command channel.
- `GW1N-2C QN88`: possible only for a tightly scoped build. 58 user IO, 2304 LUT4, 72 Kbit BSRAM, and 1 PLL leave little margin. It can fit a minimal 16ch IDES + simple token compressor + transmit-only OSPI + SPI command bridge, but it is not a comfortable first-PCB choice.

## 2K/4K Feasibility

The current 8-channel GW1NZ hard-IDES validation build uses only 54 LUTs and 73 FFs; the deserializer itself is not the LUT problem because it is hard IO logic. A 16-channel hard-IDES front end should still be small in core logic. The real sizing drivers are FIFO depth, token format, OSPI DDR timing, and the SWD/JTAG command engine.

Estimated logic budget for a minimal implementation:

- 16ch IDES capture and packer: less than 150 LUTs plus 16 IDES IOLOGIC blocks.
- Simple token compressor: about 200-600 LUTs depending token format.
- BSRAM staging FIFO: 1-4 BSRAM blocks.
- Transmit-only OSPI DDR slave: about 300-800 LUTs if it only serves capture data and avoids a full memory-mapped device model.
- SPI slave register/command plane: about 150-400 LUTs.
- SPI-controlled SWD/JTAG bit engine: about 300-800 LUTs if protocol decisions stay mostly on the host side.

Conclusion:

- 4K is enough and has useful margin.
- 2K may fit only if the feature set stays minimal and no wide debug bus is kept on-chip or on pins.

## Local Materials

Downloaded public documents:

- `docs/DS100E_GW1N_series_datasheet.pdf`
- `docs/UG103E_GW1N_package_pinout.pdf`
- `docs/UG114E_GW1N-9_pinout.pdf`
- `docs/DS117E_GW1NR_series_datasheet.pdf`
- `docs/UG119E_GW1NR_package_pinout.pdf`
- `docs/UG803E_GW1NR-9_pinout.pdf`
- `docs/UG105E_GW1N-4_pinout.pdf`
- `docs/UG171E_GW1N-2_pinout.pdf`
- `docs/UG289E_Gowin_programmable_IO.pdf`
- `docs/UG286E_Gowin_clock_user_guide.pdf`
- `docs/UG290E_programming_configuration.pdf`
- `docs/SUG283E_Gowin_primitives.pdf`
- `docs/UG284_CN_GW1N_GW1NR_schematic_guideline.pdf`

Copied from local Gowin IDE:

- `demo/gowin_ide_examples/FIFO_HS`
- `demo/gowin_ide_examples/vga_text_generator`
- `demo/gowin_ide_examples/cpu`
- `demo/gowin_ide_examples/game`
- `device_db/device_package.csv`
- `device_db/candidate_qn88_parts.csv`
- `device_db/GW1N-9/QFN88.json`
- `device_db/GW1NR-9/QFN88.json`
- `device_db/GW1N-4/QFN88.json`
- `device_db/GW1N-2C/QFN88-LV.json`

## Next Engineering Step

Create a new GW1N-9 QN88 project variant and run a pin feasibility check before PCB pinout:

- 16 hard IDES8 inputs at 400 MHz sampling
- 50 MHz or 100 MHz internal packet/compression domain
- OSPI-facing parallel/DDR output pin group reserved near one bank
- JTAG and MODE pins kept out of user IO
- MSPI/SSPI pins only reused if the selected boot mode allows it
