`timescale 1 ns / 1 ps
// Asynchronous FIFO: 2**AW words of W bits between two unrelated clocks. AW must be at least 2.
// The oldest word is on r_data whenever r_empty is low; r_en removes it.
//
// Each side sees the other side's pointer as a gray code, so a pointer caught while it changes
// reads as either its old or its new value. An old value only makes the FIFO look fuller to the
// writer, or emptier to the reader, than it is, which is safe. The bits of a pointer have to arrive
// close together for this, so scripts/vivado_build.tcl limits the delay of these wires.
//
// Known weakness: each pointer, in both directions, crosses through a single synchronizer flop,
// where two in a row is the rule. That flop feeds the full (or empty) comparator directly, and the
// flag register after the comparator is the second flop. So if the first flop goes metastable it
// has one clock period minus the comparator's delay to settle, instead of a whole period. Vivado's
// report_cdc marks these crossings critical.
//
// Assert both resets together, or the two sides disagree about the pointers. They may be released
// at different times.
module afifo #(
    parameter W  = 32,
    parameter AW = 2
) (
    // write side
    input  wire         wclk,
    input  wire         wrst_n,
    input  wire         w_en,
    input  wire [W-1:0] w_data,
    output wire         w_full,
    // read side
    input  wire         rclk,
    input  wire         rrst_n,
    input  wire         r_en,
    output wire [W-1:0] r_data,
    output wire         r_empty
);
    reg [W-1:0] mem [0:(1<<AW)-1];

    // Binary and gray pointers, with one extra bit to tell full from empty. The initial values
    // equal the reset values: a simulation that starts with reset already low has no falling edge
    // to trigger it.
    reg  [AW:0] wptr_bin  = {(AW+1){1'b0}};
    reg  [AW:0] wptr_gray = {(AW+1){1'b0}};
    reg  [AW:0] rptr_bin  = {(AW+1){1'b0}};
    reg  [AW:0] rptr_gray = {(AW+1){1'b0}};
    // The single synchronizer flop. Keep the full and empty flags registered: they are the second.
    (* ASYNC_REG = "TRUE" *)
    reg  [AW:0] wq1_rgray = {(AW+1){1'b0}};  // read pointer, as wclk sees it
    (* ASYNC_REG = "TRUE" *)
    reg  [AW:0] rq1_wgray = {(AW+1){1'b0}};  // write pointer, as rclk sees it

    wire [AW:0] wbin_next  = wptr_bin + {{AW{1'b0}}, (w_en && !w_full)};
    wire [AW:0] wgray_next = (wbin_next >> 1) ^ wbin_next;
    wire [AW:0] rbin_next  = rptr_bin + {{AW{1'b0}}, (r_en && !r_empty)};
    wire [AW:0] rgray_next = (rbin_next >> 1) ^ rbin_next;

    reg w_full_r  = 1'b0;
    reg r_empty_r = 1'b1;

    always @(posedge wclk or negedge wrst_n) begin
        if (!wrst_n) begin
            wptr_bin  <= {(AW+1){1'b0}};
            wptr_gray <= {(AW+1){1'b0}};
            wq1_rgray <= {(AW+1){1'b0}};
            w_full_r  <= 1'b0;
        end else begin
            wptr_bin  <= wbin_next;
            wptr_gray <= wgray_next;
            wq1_rgray <= rptr_gray;
            // Full: the write pointer is one lap ahead of the read pointer. In gray code that
            // inverts the top two bits and leaves the rest equal.
            w_full_r  <= (wgray_next ==
                          {~wq1_rgray[AW:AW-1], wq1_rgray[AW-2:0]});
        end
    end

    always @(posedge wclk) begin
        if (w_en && !w_full)
            mem[wptr_bin[AW-1:0]] <= w_data;
    end

    always @(posedge rclk or negedge rrst_n) begin
        if (!rrst_n) begin
            rptr_bin  <= {(AW+1){1'b0}};
            rptr_gray <= {(AW+1){1'b0}};
            rq1_wgray <= {(AW+1){1'b0}};
            r_empty_r <= 1'b1;
        end else begin
            rptr_bin  <= rbin_next;
            rptr_gray <= rgray_next;
            rq1_wgray <= wptr_gray;
            r_empty_r <= (rgray_next == rq1_wgray);
        end
    end

    assign w_full  = w_full_r;
    assign r_empty = r_empty_r;
    assign r_data  = mem[rptr_bin[AW-1:0]];
endmodule
