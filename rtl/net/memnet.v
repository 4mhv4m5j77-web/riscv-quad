`timescale 1 ns / 1 ps
`include "ring_msg.vh"
// memnet - the network that carries cache lines between four caches and the memory port.
//
// The chip has two: one for the four I-caches, one for the four D-cache banks. Like cachenet,
// each is a request ring and a response ring (ring_net4). Cache i is at node i and the memory
// port is at node 0. Every request goes to node 0 with its cache's number in the `opaque` field,
// and the response goes back to that node.
//
// Each cache side is the cache's own memory port (rtl/cache/cache.v): valid/ready, one 16-byte
// line at a time. The memory port has the same shape and connects to mem_arbiter2.
//
// mem_src_lat holds the node whose request is in progress. One register is enough because
// mem_arbiter2 accepts nothing more until the response has been taken. A memory that took several
// requests at once would need another way to route responses.
//
// Cache 0 and the memory port share node 0 without conflict: on each ring, one of them only
// sends and the other only receives.
module memnet (
    input  wire         clk,
    input  wire         rst,

    // caches: cache r uses bit r, or slice [r*W +: W]
    input  wire [3:0]   up_req_val,
    output wire [3:0]   up_req_rdy,
    input  wire [3:0]   up_req_we,
    input  wire [111:0] up_req_addr,    // 4 x [31:4]  (28-bit line address each)
    input  wire [511:0] up_req_wline,   // 4 x [127:0]
    output wire [3:0]   up_resp_val,
    input  wire [3:0]   up_resp_rdy,
    output wire [511:0] up_resp_rline,  // 4 x [127:0]

    // memory port, at node 0
    output wire         mem_req_val,
    input  wire         mem_req_rdy,
    output wire         mem_req_we,
    output wire [31:4]  mem_req_addr,
    output wire [127:0] mem_req_wline,
    input  wire         mem_resp_val,
    output wire         mem_resp_rdy,
    input  wire [127:0] mem_resp_rline
);
    localparam integer WEW     = 1;
    localparam integer AW      = 28;                 // line address [31:4]
    localparam integer LINE    = 128;
    localparam integer REQ_PL  = WEW + AW + LINE;    // 157
    localparam integer RESP_PL = LINE;               // 128
    localparam integer REQ_W   = REQ_PL + `RING_HDR_W;   // 169
    localparam integer RESP_W  = RESP_PL + `RING_HDR_W;  // 140

    // ---- request ring ----
    wire [3:0]         rq_in_val,  rq_in_rdy,  rq_out_val,  rq_out_rdy;
    wire [4*REQ_W-1:0] rq_in_flit, rq_out_flit;
    ring_net4 #(.P_PAYLOAD(REQ_PL)) u_reqring (
        .clk(clk), .rst(rst),
        .term_in_val (rq_in_val),  .term_in_rdy (rq_in_rdy),  .term_in_flit (rq_in_flit),
        .term_out_val(rq_out_val), .term_out_rdy(rq_out_rdy), .term_out_flit(rq_out_flit));

    // ---- response ring ----
    wire [3:0]          rs_in_val,  rs_in_rdy,  rs_out_val,  rs_out_rdy;
    wire [4*RESP_W-1:0] rs_in_flit, rs_out_flit;
    ring_net4 #(.P_PAYLOAD(RESP_PL)) u_respring (
        .clk(clk), .rst(rst),
        .term_in_val (rs_in_val),  .term_in_rdy (rs_in_rdy),  .term_in_flit (rs_in_flit),
        .term_out_val(rs_out_val), .term_out_rdy(rs_out_rdy), .term_out_flit(rs_out_flit));

    // ---- caches, one per node ----
    genvar i;
    generate for (i = 0; i < 4; i = i + 1) begin : g_up
        // cache i's request enters the request ring at node i, bound for node 0
        wire [REQ_PL-1:0] rq_pl = { up_req_wline[i*LINE +: LINE],
                                    up_req_addr [i*AW   +: AW],
                                    up_req_we[i] };
        // message layout: ring_msg.vh
        assign rq_in_flit[i*REQ_W +: REQ_W] = { i[1:0], 2'd0, {6'b0, i[1:0]}, rq_pl };
        assign rq_in_val[i]   = up_req_val[i];
        assign up_req_rdy[i]  = rq_in_rdy[i];

        // a response leaves the response ring at node i, for cache i
        wire [RESP_W-1:0] rs_e = rs_out_flit[i*RESP_W +: RESP_W];
        assign up_resp_rline[i*LINE +: LINE] = rs_e[0 +: LINE];
        assign up_resp_val[i] = rs_out_val[i];
        assign rs_out_rdy[i]  = up_resp_rdy[i];

        // header bits not needed here
        wire _unused_rs = &{ 1'b0, rs_e[RESP_PL +: `RING_HDR_W] };
    end endgenerate

    // ---- memory port, at node 0 ----
    wire [REQ_W-1:0] rq_e0 = rq_out_flit[0*REQ_W +: REQ_W];
    assign mem_req_we    = rq_e0[0];
    assign mem_req_addr  = rq_e0[WEW      +: AW];
    assign mem_req_wline = rq_e0[WEW+AW   +: LINE];
    assign mem_req_val   = rq_out_val[0];
    assign rq_out_rdy[0] = mem_req_rdy;

    // remember whom to answer
    reg [1:0] mem_src_lat;
    always @(posedge clk)
        if (mem_req_val && mem_req_rdy)
            mem_src_lat <= rq_e0[REQ_PL +: 2];   // opaque[1:0] = requester node

    // the response goes to that node
    assign rs_in_flit[0*RESP_W +: RESP_W] = { 2'd0, mem_src_lat, 8'b0, mem_resp_rline };
    assign rs_in_val[0]  = mem_resp_val;
    assign mem_resp_rdy  = rs_in_rdy[0];

    // nodes 1-3 never receive a request or send a response
    assign rq_out_rdy[3:1] = 3'b111;
    assign rs_in_val[3:1]  = 3'b000;
    assign rs_in_flit[1*RESP_W +: 3*RESP_W] = {(3*RESP_W){1'b0}};

    // signals not needed here
    wire _unused_hdr = &{ 1'b0,
                          rq_e0[REQ_PL+2 +: (`RING_HDR_W-2)],
                          rq_out_flit[1*REQ_W +: 3*REQ_W],
                          rq_out_val[3:1],
                          rs_in_rdy[3:1] };
endmodule
