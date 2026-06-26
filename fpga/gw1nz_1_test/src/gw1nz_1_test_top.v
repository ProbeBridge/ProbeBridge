`default_nettype none

module gw1nz_1_test_top (
    input  wire        clk20_iot10a,
    input  wire        rst_n,
    input  wire [7:0]  serial_in,

    output wire        gearbox_clk_50,
    output wire        gearbox_valid,
    output wire        pll_lock,
    output wire [7:0]  gearbox_byte,
    output wire [2:0]  gearbox_ch
);
    wire [63:0] gearbox_d_all;
    reg [63:0] gearbox_frame_buffer = 64'd0;
    reg [2:0] channel_sel = 3'd0;
    reg [7:0] gearbox_byte_r = 8'd0;
    reg [2:0] gearbox_ch_r = 3'd0;
    reg gearbox_valid_r = 1'b0;
    reg [1:0] warmup_count = 2'd0;
    wire clk400_sample;
    wire clk50_parallel;
    wire core_rst_n;

    assign core_rst_n = rst_n & pll_lock;
    assign gearbox_clk_50 = clk50_parallel;

    pll_20m_to_400m u_pll (
        .clk20(clk20_iot10a),
        .reset(!rst_n),
        .clk400(clk400_sample),
        .clk50(clk50_parallel),
        .lock(pll_lock)
    );

    always @(posedge clk50_parallel or negedge rst_n) begin
        if (!rst_n) begin
            channel_sel <= 3'd0;
            gearbox_byte_r <= 8'd0;
            gearbox_ch_r <= 3'd0;
            gearbox_valid_r <= 1'b0;
            warmup_count <= 2'd0;
        end else if (!pll_lock) begin
            channel_sel <= 3'd0;
            gearbox_byte_r <= 8'd0;
            gearbox_ch_r <= 3'd0;
            gearbox_valid_r <= 1'b0;
            warmup_count <= 2'd0;
        end else if (warmup_count != 2'd2) begin
            warmup_count <= warmup_count + 2'd1;
            gearbox_valid_r <= 1'b0;
        end else begin
            if (channel_sel == 3'd0) begin
                gearbox_frame_buffer <= gearbox_d_all;
                gearbox_byte_r <= gearbox_d_all[7:0];
            end else begin
                gearbox_byte_r <= gearbox_frame_buffer[(channel_sel * 8) +: 8];
            end
            gearbox_ch_r <= channel_sel;
            gearbox_valid_r <= 1'b1;
            channel_sel <= channel_sel + 3'd1;
        end
    end

    assign gearbox_byte = gearbox_byte_r;
    assign gearbox_ch = gearbox_ch_r;
    assign gearbox_valid = gearbox_valid_r;

    gowin_ides8_8ch u_gearbox (
        .fclk(clk400_sample),
        .pclk(clk50_parallel),
        .reset(!core_rst_n),
        .calib(1'b0),
        .din(serial_in),
        .q(gearbox_d_all)
    );
endmodule

`default_nettype wire
