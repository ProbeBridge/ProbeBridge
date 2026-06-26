`timescale 1ns/1ps
`default_nettype none

module gearbox_tb;
    reg          rst_n = 1'b0;
    reg          clk20_iot10a = 1'b0;
    wire         gearbox_clk_50;
    wire         gearbox_valid;
    wire         pll_lock;
    wire [7:0]  gearbox_byte;
    wire [2:0]  gearbox_ch;
    wire [7:0]  serial_in;
    wire [15:0] counter_word;

    integer frame_idx;
    integer frame_group;
    integer sample_idx;
    integer ch_idx;
    integer errors;
    integer frames_checked;
    reg [15:0] reconstructed;
    reg [15:0] expected;

    assign serial_in = counter_word[7:0];

    counter16_400_source u_counter16_400_source (
        .clk(dut.clk400_sample),
        .rst_n(rst_n & pll_lock),
        .enable(1'b1),
        .counter_word(counter_word)
    );

    gw1nz_1_test_top dut (
        .clk20_iot10a(clk20_iot10a),
        .rst_n(rst_n),
        .serial_in(serial_in),
        .gearbox_clk_50(gearbox_clk_50),
        .gearbox_valid(gearbox_valid),
        .pll_lock(pll_lock),
        .gearbox_byte(gearbox_byte),
        .gearbox_ch(gearbox_ch)
    );

    // Board input clock: 20 MHz crystal through IOT10A, then PLL to 400 MHz.
    always #25 clk20_iot10a = ~clk20_iot10a;

    always @(posedge gearbox_clk_50) begin
        #0.01;
        if (rst_n && pll_lock && gearbox_valid === 1'b1 && gearbox_ch !== 3'hx) begin
            frame_idx = frames_checked;
            frame_group = frames_checked / 8;
            ch_idx = frames_checked % 8;

            if (gearbox_ch !== ch_idx[2:0]) begin
                $display("ERROR ch marker got=%0d expected=%0d time=%0t", gearbox_ch, ch_idx, $time);
                errors = errors + 1;
            end

            for (sample_idx = 0; sample_idx < 8; sample_idx = sample_idx + 1) begin
                expected = (frame_group * 64) + 8 + sample_idx;
                if (gearbox_byte[7 - sample_idx] !== expected[ch_idx]) begin
                    $display("ERROR frame=%0d ch=%0d sample=%0d bit got=%0b expected=%0b byte=%02x time=%0t",
                             frame_idx, ch_idx, sample_idx, gearbox_byte[7 - sample_idx],
                             expected[ch_idx], gearbox_byte, $time);
                    errors = errors + 1;
                end
            end

            frames_checked = frames_checked + 1;
        end
    end

    initial begin
        $dumpfile("sim/gearbox_tb.vcd");
        $dumpvars(0, gearbox_tb);

        errors = 0;
        frames_checked = 0;

        repeat (8) @(posedge clk20_iot10a);
        rst_n = 1'b1;
        wait (pll_lock == 1'b1);
        repeat (4) @(posedge gearbox_clk_50);

        fork
            begin : wait_done
                wait (frames_checked >= 192 || errors != 0);
            end
            begin : sim_timeout
                #20000;
                $display("ERROR simulation timeout frames_checked=%0d pll_lock=%0b valid=%0b ch=%0h",
                         frames_checked, pll_lock, gearbox_valid, gearbox_ch);
                errors = errors + 1;
            end
        join_any
        disable wait_done;
        disable sim_timeout;

        rst_n = 1'b0;
        repeat (16) @(posedge clk20_iot10a);

        if (frames_checked < 192) begin
            $display("ERROR frames_checked=%0d expected>=192", frames_checked);
            errors = errors + 1;
        end

        if (errors == 0) begin
            $display("PASS gearbox_tb counter16_400 frames_checked=%0d", frames_checked);
            $finish;
        end else begin
            $display("FAIL gearbox_tb errors=%0d frames_checked=%0d", errors, frames_checked);
            $fatal;
        end
    end
endmodule

`default_nettype wire
