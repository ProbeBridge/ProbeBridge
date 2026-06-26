`default_nettype none

module gowin_ides8_16ch (
    input  wire        fclk,
    input  wire        pclk,
    input  wire        reset,
    input  wire        calib,
    input  wire [15:0] din,
    output wire [127:0] q
);
`ifdef SIM
    reg [7:0] shift_data [0:15];
    reg [2:0] bit_count = 3'd0;
    reg [127:0] q_r = 128'd0;

    integer sim_i;

    assign q = q_r;

    always @(posedge fclk or posedge reset) begin
        if (reset) begin
            bit_count <= 3'd0;
            q_r <= 128'd0;
            for (sim_i = 0; sim_i < 16; sim_i = sim_i + 1) begin
                shift_data[sim_i] <= 8'd0;
            end
        end else begin
            for (sim_i = 0; sim_i < 16; sim_i = sim_i + 1) begin
                shift_data[sim_i] <= {shift_data[sim_i][6:0], din[sim_i]};
            end

            if (bit_count == 3'd7) begin
                for (sim_i = 0; sim_i < 16; sim_i = sim_i + 1) begin
                    q_r[(sim_i * 8) +: 8] <= {shift_data[sim_i][6:0], din[sim_i]};
                end
                bit_count <= 3'd0;
            end else begin
                bit_count <= bit_count + 3'd1;
            end
        end
    end
`else
    genvar i;

    generate
        for (i = 0; i < 16; i = i + 1) begin : gen_ides8
            IDES8 u_ides8 (
                .Q0(q[i * 8 + 0]),
                .Q1(q[i * 8 + 1]),
                .Q2(q[i * 8 + 2]),
                .Q3(q[i * 8 + 3]),
                .Q4(q[i * 8 + 4]),
                .Q5(q[i * 8 + 5]),
                .Q6(q[i * 8 + 6]),
                .Q7(q[i * 8 + 7]),
                .D(din[i]),
                .CALIB(calib),
                .PCLK(pclk),
                .FCLK(fclk),
                .RESET(reset)
            );
        end
    endgenerate
`endif
endmodule

`default_nettype wire
