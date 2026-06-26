//Copyright (C)2014-2025 Gowin Semiconductor Corporation.
//All rights reserved.
//File Title: Template file for instantiation
//Tool Version: V1.9.11.02 (64-bit)
//Part Number: GW1N-LV4QN88C6/I5
//Device: GW1N-4
//Created Time: Fri Jun 26 15:19:10 2026

//Change the instance name and port connections to the signal names
//--------Copy here to design--------

	Gowin_DDR your_instance_name(
		.din(din), //input [15:0] din
		.fclk(fclk), //input fclk
		.pclk(pclk), //output pclk
		.reset(reset), //input reset
		.calib(calib), //input calib
		.q(q) //output [127:0] q
	);

//--------Copy end-------------------
