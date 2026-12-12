`timescale 1 ns / 1 ps
`include "ring_msg.vh"
// ring_net4 - a four-node ring: four ring_router instances wired in a circle.
//
// Node i sends clockwise to node i+1 and counter-clockwise to node i-1. Each node also has a
// terminal port, where messages enter and leave the ring. Node t's port uses bit t, or slice
// [t*W +: W].
module ring_net4 #(
    parameter integer P_PAYLOAD = 32
) (
    input  wire                     clk,
    input  wire                     rst,
    // messages entering the ring
    input  wire [3:0]               term_in_val,
    output wire [3:0]               term_in_rdy,
    input  wire [4*(P_PAYLOAD+`RING_HDR_W)-1:0] term_in_flit,
    // messages leaving the ring
    output wire [3:0]               term_out_val,
    input  wire [3:0]               term_out_rdy,
    output wire [4*(P_PAYLOAD+`RING_HDR_W)-1:0] term_out_flit
);
    localparam integer W = P_PAYLOAD + `RING_HDR_W;

    // Link i leaves node i: clockwise on cw_*, counter-clockwise on cc_*.
    // _v = valid, _r = ready (from the receiving node), _f = flit.
    wire [3:0]     cw_v,  cw_r;
    wire [4*W-1:0] cw_f;
    wire [3:0]     cc_v,  cc_r;
    wire [4*W-1:0] cc_f;

    genvar i;
    generate
        for (i = 0; i < 4; i = i + 1) begin : g_node
            ring_router #(.P_NODE(i[1:0]), .P_PAYLOAD(P_PAYLOAD)) u_r (
                .clk(clk), .rst(rst),
                // terminal
                .term_in_val (term_in_val [i]),
                .term_in_rdy (term_in_rdy [i]),
                .term_in_flit(term_in_flit[i*W +: W]),
                .term_out_val (term_out_val [i]),
                .term_out_rdy (term_out_rdy [i]),
                .term_out_flit(term_out_flit[i*W +: W]),
                // clockwise: out=link i, in=link (i-1)
                .cw_in_val (cw_v[(i+3)%4]),
                .cw_in_rdy (cw_r[(i+3)%4]),
                .cw_in_flit(cw_f[((i+3)%4)*W +: W]),
                .cw_out_val (cw_v[i]),
                .cw_out_rdy (cw_r[i]),
                .cw_out_flit(cw_f[i*W +: W]),
                // counter-clockwise: out=link i, in=link (i+1)
                .ccw_in_val (cc_v[(i+1)%4]),
                .ccw_in_rdy (cc_r[(i+1)%4]),
                .ccw_in_flit(cc_f[((i+1)%4)*W +: W]),
                .ccw_out_val (cc_v[i]),
                .ccw_out_rdy (cc_r[i]),
                .ccw_out_flit(cc_f[i*W +: W])
            );
        end
    endgenerate
endmodule
