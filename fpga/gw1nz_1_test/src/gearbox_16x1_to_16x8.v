`default_nettype none

module gearbox_16x1_to_16x8 (
    input  wire         sample_clk,
    input  wire         rst_n,
    input  wire         enable,
    input  wire [15:0]  serial_in,
    output reg          parallel_clk,
    output reg          parallel_valid,
    output reg  [127:0] parallel_data
);
    reg [2:0]   bit_count;
    reg         frame_ready;
    reg [127:0] shift_data;

    integer i;

    always @(posedge sample_clk or negedge rst_n) begin
        if (!rst_n) begin
            bit_count    <= 3'd0;
            frame_ready  <= 1'b0;
            shift_data   <= 128'h0;
            parallel_data  <= 128'h0;
            parallel_clk   <= 1'b0;
            parallel_valid <= 1'b0;
        end else if (!enable) begin
            bit_count      <= 3'd0;
            frame_ready    <= 1'b0;
            shift_data     <= 128'h0;
            parallel_clk   <= 1'b0;
            parallel_valid <= 1'b0;
        end else begin
            parallel_clk <= bit_count[2];
            parallel_valid <= 1'b0;

            for (i = 0; i < 16; i = i + 1) begin
                shift_data[(i * 8) +: 8] <= {shift_data[(i * 8) +: 7], serial_in[i]};
            end

            if (frame_ready) begin
                parallel_data <= shift_data;
                parallel_valid <= 1'b1;
                frame_ready <= 1'b0;
            end

            if (bit_count == 3'd7) begin
                frame_ready <= 1'b1;
                bit_count      <= 3'd0;
            end else begin
                bit_count <= bit_count + 3'd1;
            end
        end
    end
endmodule

`default_nettype wire
