`timescale 1 ns / 1 ps
`include "ring_msg.vh"
// cachenet - the network between the four cores and the four D-cache banks.
//
// It is two rings (ring_net4), one for requests and one for responses. Core i and bank i share
// node i of both. Address bits [5:4] choose the bank. A request carries its hart number in the
// `opaque` field, and the response goes back to that node.
//
// Both sides have the cache's own valid/ready request and response ports (rtl/cache/cache.v).
// core_req_hart[i] must be i, or the response goes to the wrong core.
//
// hart_lat[i] holds the hart that bank i is serving. One register is enough because a bank
// accepts a new request no earlier than the clock edge on which its last response enters the
// ring, and on that edge the response still uses the old value. A bank that accepted requests
// sooner would need another way to route responses.
module cachenet (
    input  wire         clk,
    input  wire         rst,

    // core side: core r uses bit r, or slice [r*W +: W]
    input  wire [3:0]   core_req_val,
    output wire [3:0]   core_req_rdy,
    input  wire [23:0]  core_req_op,      // 4 x [5:0]
    input  wire [127:0] core_req_addr,    // 4 x [31:0]
    input  wire [127:0] core_req_wdata,   // 4 x [31:0]
    input  wire [15:0]  core_req_wstrb,   // 4 x [3:0]
    input  wire [7:0]   core_req_hart,    // 4 x [1:0]
    output wire [3:0]   core_resp_val,
    input  wire [3:0]   core_resp_rdy,
    output wire [127:0] core_resp_rdata,  // 4 x [31:0]
    output wire [3:0]   core_resp_scfail,

    // bank side, laid out the same way
    output wire [3:0]   bank_req_val,
    input  wire [3:0]   bank_req_rdy,
    output wire [23:0]  bank_req_op,
    output wire [127:0] bank_req_addr,
    output wire [127:0] bank_req_wdata,
    output wire [15:0]  bank_req_wstrb,
    output wire [7:0]   bank_req_hart,
    input  wire [3:0]   bank_resp_val,
    output wire [3:0]   bank_resp_rdy,
    input  wire [127:0] bank_resp_rdata,
    input  wire [3:0]   bank_resp_scfail
);
    localparam integer OPW    = 6;
    localparam integer AW     = 32;
    localparam integer DW     = 32;
    localparam integer STRBW  = 4;
    localparam integer REQ_PL  = OPW + AW + DW + STRBW;      // 74
    localparam integer RESP_PL = DW + 1;                     // 33
    localparam integer REQ_W   = REQ_PL + `RING_HDR_W;       // 86
    localparam integer RESP_W  = RESP_PL + `RING_HDR_W;      // 45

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

    // the hart each bank is serving
    reg [1:0] hart_lat [0:3];

    genvar i;
    generate for (i = 0; i < 4; i = i + 1) begin : g_tile
        // core i's request enters the request ring at node i
        wire [1:0]        rq_dest = core_req_addr[i*AW + 4 +: 2];   // addr[5:4] = bank id
        wire [1:0]        rq_hart = core_req_hart[i*2 +: 2];
        wire [REQ_PL-1:0] rq_pl   = { core_req_wstrb[i*STRBW +: STRBW],
                                      core_req_wdata[i*DW    +: DW],
                                      core_req_addr [i*AW    +: AW],
                                      core_req_op   [i*OPW   +: OPW] };
        // message layout: ring_msg.vh
        assign rq_in_flit[i*REQ_W +: REQ_W] = { i[1:0], rq_dest, {6'b0, rq_hart}, rq_pl };
        assign rq_in_val[i]    = core_req_val[i];
        assign core_req_rdy[i] = rq_in_rdy[i];

        // a request leaves the ring at node i, for bank i
        wire [REQ_W-1:0] rq_e = rq_out_flit[i*REQ_W +: REQ_W];
        assign bank_req_op   [i*OPW   +: OPW]   = rq_e[0                 +: OPW];
        assign bank_req_addr [i*AW    +: AW]    = rq_e[OPW               +: AW];
        assign bank_req_wdata[i*DW    +: DW]    = rq_e[OPW+AW            +: DW];
        assign bank_req_wstrb[i*STRBW +: STRBW] = rq_e[OPW+AW+DW         +: STRBW];
        assign bank_req_hart [i*2     +: 2]     = rq_e[REQ_PL            +: 2];   // opaque[1:0]
        assign bank_req_val[i] = rq_out_val[i];
        assign rq_out_rdy[i]   = bank_req_rdy[i];

        // remember whom to answer
        always @(posedge clk)
            if (bank_req_val[i] && bank_req_rdy[i])
                hart_lat[i] <= rq_e[REQ_PL +: 2];

        // bank i's response enters the response ring, bound for that hart's node
        wire [RESP_PL-1:0] rs_pl = { bank_resp_scfail[i], bank_resp_rdata[i*DW +: DW] };
        assign rs_in_flit[i*RESP_W +: RESP_W] = { i[1:0], hart_lat[i], 8'b0, rs_pl };
        assign rs_in_val[i]     = bank_resp_val[i];
        assign bank_resp_rdy[i] = rs_in_rdy[i];

        // a response leaves the ring at node i, for core i
        wire [RESP_W-1:0] rs_e = rs_out_flit[i*RESP_W +: RESP_W];
        assign core_resp_rdata[i*DW +: DW] = rs_e[0  +: DW];
        assign core_resp_scfail[i]         = rs_e[DW];
        assign core_resp_val[i] = rs_out_val[i];
        assign rs_out_rdy[i]    = core_resp_rdy[i];

        // header bits not needed here
        wire _unused_hdr = &{ 1'b0, rq_e[REQ_PL+2 +: 10], rs_e[RESP_PL +: 12] };
    end endgenerate
endmodule
