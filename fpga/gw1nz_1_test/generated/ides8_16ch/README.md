# gowin_ides8_16ch

This wrapper follows Gowin's generated DDR IP template style for the hard
`IDES8` input deserializer primitive:

`D/FCLK/PCLK/RESET/CALIB -> Q0..Q7`

`GowinModGen.exe` only accepts `.mod` generator files. The installed Gowin
V1.9.11.02 package exposes `IDES8` as a hardware primitive and does not include
a standalone IDES8/Gearbox `.mod` or `.ipspec` generator template. The wrapper
therefore keeps the generated-code boundary explicit while still forcing
synthesis to use hard `IDES8` blocks instead of LUT shift logic.
