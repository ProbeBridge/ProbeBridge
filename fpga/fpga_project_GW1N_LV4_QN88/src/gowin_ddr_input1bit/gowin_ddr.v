//
//Written by GowinSynthesis
//Tool Version "V1.9.11.02 (64-bit)"
//Fri Jun 26 15:26:33 2026

//Source file index table:
//file0 "\D:/Gowin/Gowin_V1.9.11.02_x64/IDE/ipcore/DDR/data/ddr.v"
`timescale 100 ps/100 ps
module Gowin_DDR (
  din,
  fclk,
  pclk,
  reset,
  calib,
  q
)
;
input [0:0] din;
input fclk;
input pclk;
input reset;
input calib;
output [7:0] q;
wire VCC;
wire GND;
  IDES8 \ides8_gen[0].ides8_inst  (
    .Q0(q[0]),
    .Q1(q[1]),
    .Q2(q[2]),
    .Q3(q[3]),
    .Q4(q[4]),
    .Q5(q[5]),
    .Q6(q[6]),
    .Q7(q[7]),
    .D(din[0]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  VCC VCC_cZ (
    .V(VCC)
);
  GND GND_cZ (
    .G(GND)
);
  GSR GSR (
    .GSRI(VCC) 
);
endmodule /* Gowin_DDR */
