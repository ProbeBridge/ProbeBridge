//
//Written by GowinSynthesis
//Tool Version "V1.9.11.02 (64-bit)"
//Fri Jun 26 15:19:10 2026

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
input [15:0] din;
input fclk;
output pclk;
input reset;
input calib;
output [127:0] q;
wire n4_7;
wire VCC;
wire GND;
  CLKDIV clkdiv_inst (
    .CLKOUT(pclk),
    .CALIB(GND),
    .HCLKIN(fclk),
    .RESETN(n4_7) 
);
defparam clkdiv_inst.DIV_MODE="4";
  IDES8 \ides8_gen[0].ides8_inst  (
    .Q0(q[0]),
    .Q1(q[16]),
    .Q2(q[32]),
    .Q3(q[48]),
    .Q4(q[64]),
    .Q5(q[80]),
    .Q6(q[96]),
    .Q7(q[112]),
    .D(din[0]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[1].ides8_inst  (
    .Q0(q[1]),
    .Q1(q[17]),
    .Q2(q[33]),
    .Q3(q[49]),
    .Q4(q[65]),
    .Q5(q[81]),
    .Q6(q[97]),
    .Q7(q[113]),
    .D(din[1]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[2].ides8_inst  (
    .Q0(q[2]),
    .Q1(q[18]),
    .Q2(q[34]),
    .Q3(q[50]),
    .Q4(q[66]),
    .Q5(q[82]),
    .Q6(q[98]),
    .Q7(q[114]),
    .D(din[2]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[3].ides8_inst  (
    .Q0(q[3]),
    .Q1(q[19]),
    .Q2(q[35]),
    .Q3(q[51]),
    .Q4(q[67]),
    .Q5(q[83]),
    .Q6(q[99]),
    .Q7(q[115]),
    .D(din[3]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[4].ides8_inst  (
    .Q0(q[4]),
    .Q1(q[20]),
    .Q2(q[36]),
    .Q3(q[52]),
    .Q4(q[68]),
    .Q5(q[84]),
    .Q6(q[100]),
    .Q7(q[116]),
    .D(din[4]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[5].ides8_inst  (
    .Q0(q[5]),
    .Q1(q[21]),
    .Q2(q[37]),
    .Q3(q[53]),
    .Q4(q[69]),
    .Q5(q[85]),
    .Q6(q[101]),
    .Q7(q[117]),
    .D(din[5]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[6].ides8_inst  (
    .Q0(q[6]),
    .Q1(q[22]),
    .Q2(q[38]),
    .Q3(q[54]),
    .Q4(q[70]),
    .Q5(q[86]),
    .Q6(q[102]),
    .Q7(q[118]),
    .D(din[6]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[7].ides8_inst  (
    .Q0(q[7]),
    .Q1(q[23]),
    .Q2(q[39]),
    .Q3(q[55]),
    .Q4(q[71]),
    .Q5(q[87]),
    .Q6(q[103]),
    .Q7(q[119]),
    .D(din[7]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[8].ides8_inst  (
    .Q0(q[8]),
    .Q1(q[24]),
    .Q2(q[40]),
    .Q3(q[56]),
    .Q4(q[72]),
    .Q5(q[88]),
    .Q6(q[104]),
    .Q7(q[120]),
    .D(din[8]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[9].ides8_inst  (
    .Q0(q[9]),
    .Q1(q[25]),
    .Q2(q[41]),
    .Q3(q[57]),
    .Q4(q[73]),
    .Q5(q[89]),
    .Q6(q[105]),
    .Q7(q[121]),
    .D(din[9]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[10].ides8_inst  (
    .Q0(q[10]),
    .Q1(q[26]),
    .Q2(q[42]),
    .Q3(q[58]),
    .Q4(q[74]),
    .Q5(q[90]),
    .Q6(q[106]),
    .Q7(q[122]),
    .D(din[10]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[11].ides8_inst  (
    .Q0(q[11]),
    .Q1(q[27]),
    .Q2(q[43]),
    .Q3(q[59]),
    .Q4(q[75]),
    .Q5(q[91]),
    .Q6(q[107]),
    .Q7(q[123]),
    .D(din[11]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[12].ides8_inst  (
    .Q0(q[12]),
    .Q1(q[28]),
    .Q2(q[44]),
    .Q3(q[60]),
    .Q4(q[76]),
    .Q5(q[92]),
    .Q6(q[108]),
    .Q7(q[124]),
    .D(din[12]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[13].ides8_inst  (
    .Q0(q[13]),
    .Q1(q[29]),
    .Q2(q[45]),
    .Q3(q[61]),
    .Q4(q[77]),
    .Q5(q[93]),
    .Q6(q[109]),
    .Q7(q[125]),
    .D(din[13]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[14].ides8_inst  (
    .Q0(q[14]),
    .Q1(q[30]),
    .Q2(q[46]),
    .Q3(q[62]),
    .Q4(q[78]),
    .Q5(q[94]),
    .Q6(q[110]),
    .Q7(q[126]),
    .D(din[14]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  IDES8 \ides8_gen[15].ides8_inst  (
    .Q0(q[15]),
    .Q1(q[31]),
    .Q2(q[47]),
    .Q3(q[63]),
    .Q4(q[79]),
    .Q5(q[95]),
    .Q6(q[111]),
    .Q7(q[127]),
    .D(din[15]),
    .CALIB(calib),
    .PCLK(pclk),
    .FCLK(fclk),
    .RESET(reset) 
);
  INV n4_s2 (
    .O(n4_7),
    .I(reset) 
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
