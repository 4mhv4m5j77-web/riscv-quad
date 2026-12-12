`timescale 1 ns / 1 ps
`include "ring_msg.vh"
// ring_router - one node of a four-node ring. Three inputs, three outputs.
//
// Messages, one flit each, enter from this node's own unit (the terminal) and from the neighbour
// on each side. A message for this node leaves at the terminal. Any other takes the shorter way
// round, or clockwise if both are equal. Clockwise is towards the next higher node number.
//
// Each input has a four-entry queue, and each output picks among the inputs round-robin. A message
// leaves its queue only when the output's valid and ready are both high, so none is lost or
// duplicated.
//
// Why the ring should not deadlock: a ring deadlocks when all its queues are full and each waits
// for the next. Here at most four messages are on a ring at once, because each core or cache has
// one request outstanding. A queue holds four, so if one is full, no message is left to wait for
// it. Responses have their own ring, so waiting requests cannot block them. This is an argument,
// not a proof: the ring does not enforce that limit, and it relies on the unit at each terminal
// eventually taking its messages.
module ring_router #(
    parameter [1:0]   P_NODE    = 2'd0,     // this node's number
    parameter integer P_PAYLOAD = 32        // payload width
) (
    input  wire                              clk,
    input  wire                              rst,

    // terminal: in from this node's own unit, and out to it
    input  wire                              term_in_val,
    output wire                              term_in_rdy,
    input  wire [P_PAYLOAD+`RING_HDR_W-1:0]  term_in_flit,
    output wire                              term_out_val,
    input  wire                              term_out_rdy,
    output wire [P_PAYLOAD+`RING_HDR_W-1:0]  term_out_flit,

    // clockwise: in from node P_NODE-1, out to node P_NODE+1
    input  wire                              cw_in_val,
    output wire                              cw_in_rdy,
    input  wire [P_PAYLOAD+`RING_HDR_W-1:0]  cw_in_flit,
    output wire                              cw_out_val,
    input  wire                              cw_out_rdy,
    output wire [P_PAYLOAD+`RING_HDR_W-1:0]  cw_out_flit,

    // counter-clockwise: in from node P_NODE+1, out to node P_NODE-1
    input  wire                              ccw_in_val,
    output wire                              ccw_in_rdy,
    input  wire [P_PAYLOAD+`RING_HDR_W-1:0]  ccw_in_flit,
    output wire                              ccw_out_val,
    input  wire                              ccw_out_rdy,
    output wire [P_PAYLOAD+`RING_HDR_W-1:0]  ccw_out_flit
);
    localparam integer W = P_PAYLOAD + `RING_HDR_W;

    // ------------------------------------------------------ input queues
    // In the 3-bit vectors below, bit 0 is the terminal input, bit 1 clockwise, bit 2
    // counter-clockwise.
    wire         hv_t,  hv_cw,  hv_ccw;      // queue not empty
    wire [W-1:0] hd_t,  hd_cw,  hd_ccw;      // its oldest flit
    wire         deq_t, deq_cw, deq_ccw;     // remove that flit

    ring_iq #(.W(W), .DEPTH(4)) u_iq_t (
        .clk(clk), .rst(rst),
        .wr_val(term_in_val), .wr_rdy(term_in_rdy), .wr_flit(term_in_flit),
        .rd_val(hv_t), .rd_flit(hd_t), .rd_deq(deq_t));
    ring_iq #(.W(W), .DEPTH(4)) u_iq_cw (
        .clk(clk), .rst(rst),
        .wr_val(cw_in_val), .wr_rdy(cw_in_rdy), .wr_flit(cw_in_flit),
        .rd_val(hv_cw), .rd_flit(hd_cw), .rd_deq(deq_cw));
    ring_iq #(.W(W), .DEPTH(4)) u_iq_ccw (
        .clk(clk), .rst(rst),
        .wr_val(ccw_in_val), .wr_rdy(ccw_in_rdy), .wr_flit(ccw_in_flit),
        .rd_val(hv_ccw), .rd_flit(hd_ccw), .rd_deq(deq_ccw));

    // -------------------------------------------------------- routing
    // From the destination alone, each input wants exactly one output.
    wire [1:0] dst_t   = hd_t  [P_PAYLOAD+`RING_DEST_OFF +: `RING_DEST_W];
    wire [1:0] dst_cw  = hd_cw [P_PAYLOAD+`RING_DEST_OFF +: `RING_DEST_W];
    wire [1:0] dst_ccw = hd_ccw[P_PAYLOAD+`RING_DEST_OFF +: `RING_DEST_W];
    wire [1:0] dif_t   = dst_t   - P_NODE;   // (dest-node) mod 4
    wire [1:0] dif_cw  = dst_cw  - P_NODE;
    wire [1:0] dif_ccw = dst_ccw - P_NODE;

    // T = leave at the terminal, W = clockwise, C = counter-clockwise
    wire wantT_t   = hv_t   && (dif_t   == 2'd0);
    wire wantT_cw  = hv_cw  && (dif_cw  == 2'd0);
    wire wantT_ccw = hv_ccw && (dif_ccw == 2'd0);
    wire wantW_t   = hv_t   && (dif_t   == 2'd1 || dif_t   == 2'd2);
    wire wantW_cw  = hv_cw  && (dif_cw  == 2'd1 || dif_cw  == 2'd2);
    wire wantW_ccw = hv_ccw && (dif_ccw == 2'd1 || dif_ccw == 2'd2);
    wire wantC_t   = hv_t   && (dif_t   == 2'd3);
    wire wantC_cw  = hv_cw  && (dif_cw  == 2'd3);
    wire wantC_ccw = hv_ccw && (dif_ccw == 2'd3);

    // ------------------------------------------------------- arbitration
    wire [2:0] reqT = { wantT_ccw, wantT_cw, wantT_t };
    wire [2:0] reqW = { wantW_ccw, wantW_cw, wantW_t };
    wire [2:0] reqC = { wantC_ccw, wantC_cw, wantC_t };

    // Once an output offers a flit it keeps that choice (lock*_r, sel*_r) until the flit is taken,
    // so what it offers never changes while it waits.
    reg  [1:0] ptrT, ptrW, ptrC;             // which input has first claim
    reg        lockT_r, lockW_r, lockC_r;
    reg  [2:0] selT_r,  selW_r,  selC_r;     // locked one-hot grant

    wire [2:0] gntT = lockT_r ? selT_r : rr3(reqT, ptrT);
    wire [2:0] gntW = lockW_r ? selW_r : rr3(reqW, ptrW);
    wire [2:0] gntC = lockC_r ? selC_r : rr3(reqC, ptrC);

    wire [W-1:0] flitT = gntT[0] ? hd_t : (gntT[1] ? hd_cw : hd_ccw);
    wire [W-1:0] flitW = gntW[0] ? hd_t : (gntW[1] ? hd_cw : hd_ccw);
    wire [W-1:0] flitC = gntC[0] ? hd_t : (gntC[1] ? hd_cw : hd_ccw);

    assign term_out_val  = lockT_r || (|reqT);   assign term_out_flit = flitT;
    assign cw_out_val    = lockW_r || (|reqW);   assign cw_out_flit   = flitW;
    assign ccw_out_val   = lockC_r || (|reqC);   assign ccw_out_flit  = flitC;

    wire fireT = term_out_val && term_out_rdy;
    wire fireW = cw_out_val   && cw_out_rdy;
    wire fireC = ccw_out_val  && ccw_out_rdy;

    assign deq_t   = (gntT[0] && fireT) || (gntW[0] && fireW) || (gntC[0] && fireC);
    assign deq_cw  = (gntT[1] && fireT) || (gntW[1] && fireW) || (gntC[1] && fireC);
    assign deq_ccw = (gntT[2] && fireT) || (gntW[2] && fireW) || (gntC[2] && fireC);

    always @(posedge clk) begin
        if (rst) begin
            ptrT <= 2'd0;  ptrW <= 2'd0;  ptrC <= 2'd0;
            lockT_r <= 1'b0;  lockW_r <= 1'b0;  lockC_r <= 1'b0;
            selT_r <= 3'b000;  selW_r <= 3'b000;  selC_r <= 3'b000;
        end else begin
            if (fireT)                  begin lockT_r <= 1'b0; ptrT <= nextptr(gntT); end
            else if (term_out_val)      begin lockT_r <= 1'b1; selT_r <= gntT;        end
            if (fireW)                  begin lockW_r <= 1'b0; ptrW <= nextptr(gntW); end
            else if (cw_out_val)        begin lockW_r <= 1'b1; selW_r <= gntW;        end
            if (fireC)                  begin lockC_r <= 1'b0; ptrC <= nextptr(gntC); end
            else if (ccw_out_val)       begin lockC_r <= 1'b1; selC_r <= gntC;        end
        end
    end

    // ---------------------------------------------------------- functions
    // round-robin: one-hot grant of the first request at or after `start`
    function [2:0] rr3;
        input [2:0] req;
        input [1:0] start;
        begin
            rr3 = 3'b000;
            if (req != 3'b000) begin
                case (start)
                    2'd0:    rr3 = req[0] ? 3'b001 : req[1] ? 3'b010 : 3'b100;
                    2'd1:    rr3 = req[1] ? 3'b010 : req[2] ? 3'b100 : 3'b001;
                    default: rr3 = req[2] ? 3'b100 : req[0] ? 3'b001 : 3'b010;
                endcase
            end
        end
    endfunction

    // the input after the one just served
    function [1:0] nextptr;
        input [2:0] gnt;
        begin
            case (gnt)
                3'b001:  nextptr = 2'd1;   // served 0 -> next 1
                3'b010:  nextptr = 2'd2;   // served 1 -> next 2
                default: nextptr = 2'd0;   // served 2 -> next 0
            endcase
        end
    endfunction
endmodule
