`default_nettype none

module counter16_400_source (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        enable,
    output reg  [15:0] counter_word
);
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            counter_word <= 16'h0000;
        end else if (!enable) begin
            counter_word <= 16'h0000;
        end else begin
            counter_word <= counter_word + 16'h0001;
        end
    end
endmodule

`default_nettype wire

