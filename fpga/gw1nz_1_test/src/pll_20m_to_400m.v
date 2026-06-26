`default_nettype none

module pll_20m_to_400m (
    input  wire clk20,
    input  wire reset,
    output wire clk400,
    output wire clk50,
    output wire lock
);
`ifdef SIM
    reg clk400_r = 1'b0;
    reg clk50_r = 1'b0;
    reg [2:0] div_count = 3'd0;
    reg lock_r = 1'b0;

    assign clk400 = clk400_r;
    assign clk50 = clk50_r;
    assign lock = lock_r;

    always #1.25 clk400_r = ~clk400_r;

    always @(posedge clk400_r or posedge reset) begin
        if (reset) begin
            div_count <= 3'd0;
            clk50_r <= 1'b0;
        end else begin
            div_count <= div_count + 3'd1;
            if (div_count == 3'd3) begin
                clk50_r <= ~clk50_r;
                div_count <= 3'd0;
            end
        end
    end

    always @(posedge clk20 or posedge reset) begin
        if (reset) begin
            lock_r <= 1'b0;
        end else begin
            lock_r <= 1'b1;
        end
    end
`else
    wire clkoutp_unused;
    wire clkoutd3_unused;
    wire gw_gnd;

    assign gw_gnd = 1'b0;

    rPLL u_rpll (
        .CLKOUT(clk400),
        .LOCK(lock),
        .CLKOUTP(clkoutp_unused),
        .CLKOUTD(clk50),
        .CLKOUTD3(clkoutd3_unused),
        .RESET(reset),
        .RESET_P(gw_gnd),
        .CLKIN(clk20),
        .CLKFB(gw_gnd),
        .FBDSEL({gw_gnd, gw_gnd, gw_gnd, gw_gnd, gw_gnd, gw_gnd}),
        .IDSEL({gw_gnd, gw_gnd, gw_gnd, gw_gnd, gw_gnd, gw_gnd}),
        .ODSEL({gw_gnd, gw_gnd, gw_gnd, gw_gnd, gw_gnd, gw_gnd}),
        .PSDA({gw_gnd, gw_gnd, gw_gnd, gw_gnd}),
        .DUTYDA({gw_gnd, gw_gnd, gw_gnd, gw_gnd}),
        .FDLY({gw_gnd, gw_gnd, gw_gnd, gw_gnd})
    );

    defparam u_rpll.FCLKIN = "20";
    defparam u_rpll.DYN_IDIV_SEL = "false";
    defparam u_rpll.IDIV_SEL = 0;
    defparam u_rpll.DYN_FBDIV_SEL = "false";
    defparam u_rpll.FBDIV_SEL = 19;
    defparam u_rpll.DYN_ODIV_SEL = "false";
    defparam u_rpll.ODIV_SEL = 2;
    defparam u_rpll.PSDA_SEL = "0000";
    defparam u_rpll.DYN_DA_EN = "false";
    defparam u_rpll.DUTYDA_SEL = "1000";
    defparam u_rpll.CLKOUT_FT_DIR = 1'b1;
    defparam u_rpll.CLKOUTP_FT_DIR = 1'b1;
    defparam u_rpll.CLKOUT_DLY_STEP = 0;
    defparam u_rpll.CLKOUTP_DLY_STEP = 0;
    defparam u_rpll.CLKFB_SEL = "internal";
    defparam u_rpll.CLKOUT_BYPASS = "false";
    defparam u_rpll.CLKOUTP_BYPASS = "false";
    defparam u_rpll.CLKOUTD_BYPASS = "false";
    defparam u_rpll.DYN_SDIV_SEL = 8;
    defparam u_rpll.CLKOUTD_SRC = "CLKOUT";
    defparam u_rpll.CLKOUTD3_SRC = "CLKOUT";
    defparam u_rpll.DEVICE = "GW1NZ-1";
`endif
endmodule

`default_nettype wire
