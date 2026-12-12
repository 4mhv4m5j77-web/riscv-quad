`timescale 1 ns / 1 ps
// ring_iq - the input queue of a ring router: a small FIFO.
//
// wr_rdy means "not full" and nothing more. It stays low on a full queue even if a read is freeing
// a slot in the same cycle. Otherwise each queue's ready would depend on the next queue's, and
// around a ring that is a combinational loop.
module ring_iq #(
    parameter integer W     = 32,   // flit width
    parameter integer DEPTH = 4     // entries: a power of two, at least 2
) (
    input  wire         clk,
    input  wire         rst,
    // write side
    input  wire         wr_val,
    output wire         wr_rdy,
    input  wire [W-1:0] wr_flit,
    // read side
    output wire         rd_val,     // not empty
    output wire [W-1:0] rd_flit,    // the oldest entry
    input  wire         rd_deq      // remove it
);
    localparam integer AW = (DEPTH <= 1) ? 1 : $clog2(DEPTH);

    reg [W-1:0] mem [0:DEPTH-1];
    reg [AW-1:0] rdp;
    reg [AW-1:0] wrp;
    reg [AW:0]   cnt;               // 0..DEPTH, one bit wider than the index

    wire full  = (cnt == DEPTH[AW:0]);
    wire empty = (cnt == {(AW+1){1'b0}});

    assign wr_rdy  = !full;
    assign rd_val  = !empty;
    assign rd_flit = mem[rdp];

    wire enq = wr_val && !full;
    wire deq = rd_deq && !empty;

    always @(posedge clk) begin
        if (rst) begin
            rdp <= {AW{1'b0}};
            wrp <= {AW{1'b0}};
            cnt <= {(AW+1){1'b0}};
        end else begin
            if (enq) begin
                mem[wrp] <= wr_flit;
                wrp <= wrp + {{(AW-1){1'b0}}, 1'b1};
            end
            if (deq) begin
                rdp <= rdp + {{(AW-1){1'b0}}, 1'b1};
            end
            cnt <= cnt + (enq ? {{AW{1'b0}}, 1'b1} : {(AW+1){1'b0}})
                       - (deq ? {{AW{1'b0}}, 1'b1} : {(AW+1){1'b0}});
        end
    end
endmodule
