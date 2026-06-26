# gowin_ides8_8ch

8-channel hard input deserializer wrapper using Gowin `IDES8` primitives.

This is intentionally limited to 8 channels so the QN48 package can keep JTAG
and configuration pins unavailable for GPIO while still exposing `clk`,
`valid`, `byte[7:0]`, and `ch[2:0]` to the logic analyzer.
