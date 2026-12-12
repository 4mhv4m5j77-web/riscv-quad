`timescale 1 ns / 1 ps
// bext - the Zba and Zbb instructions (RV32), combinational. It works beside the ALU in the X
// stage, on the same two operands; min and max reuse the ALU's lt and ltu. There are 20 function
// codes for 21 instructions, because ror and rori share one. The decoder in core.v writes the
// codes as plain numbers, so a change here needs one there.
module bext (
    input  wire [31:0] in0,   // rs1
    input  wire [31:0] in1,   // rs2, or the immediate (rori: bits [4:0] are the shift amount)
    input  wire [4:0]  fn,
    input  wire        lt,    // $signed(in0) < $signed(in1), from alu.v
    input  wire        ltu,   // in0 < in1, from alu.v
    output reg  [31:0] out
);
    localparam [4:0] B_ANDN  = 5'd0,  B_ORN   = 5'd1,  B_XNOR  = 5'd2;
    localparam [4:0] B_CLZ   = 5'd3,  B_CTZ   = 5'd4,  B_CPOP  = 5'd5;
    localparam [4:0] B_MAX   = 5'd6,  B_MAXU  = 5'd7,  B_MIN   = 5'd8;
    localparam [4:0] B_MINU  = 5'd9,  B_SEXTB = 5'd10, B_SEXTH = 5'd11;
    localparam [4:0] B_ZEXTH = 5'd12, B_ROL   = 5'd13, B_ROR   = 5'd14;
    localparam [4:0] B_ORCB  = 5'd15, B_REV8  = 5'd16, B_SH1ADD = 5'd17;
    localparam [4:0] B_SH2ADD = 5'd18, B_SH3ADD = 5'd19;

    wire [31:0] rev_in0;
    genvar gi;
    generate
        for (gi = 0; gi < 32; gi = gi + 1) begin : g_rev
            assign rev_in0[gi] = in0[31-gi];
        end
    endgenerate

    wire [5:0] clz_n, ctz_n, cpop_n;
    bext_lzc32 u_clz (.v(in0),     .n(clz_n));
    bext_lzc32 u_ctz (.v(rev_in0), .n(ctz_n));   // ctz(x) = clz(bitrev(x))
    bext_pop32 u_pop (.v(in0),     .n(cpop_n));

    // rotate right by ramt, one stage per bit of it; rol by s is ror by 32-s
    wire [4:0]  sh   = in1[4:0];
    wire [4:0]  ramt = (fn == B_ROL) ? (5'd0 - sh) : sh;
    wire [31:0] r0 = ramt[0] ? {in0[0],     in0[31:1]}  : in0;
    wire [31:0] r1 = ramt[1] ? {r0[1:0],   r0[31:2]}   : r0;
    wire [31:0] r2 = ramt[2] ? {r1[3:0],   r1[31:4]}   : r1;
    wire [31:0] r3 = ramt[3] ? {r2[7:0],   r2[31:8]}   : r2;
    wire [31:0] rot = ramt[4] ? {r3[15:0], r3[31:16]}  : r3;

    always @(*) begin
        case (fn)
            B_ANDN:   out = in0 & ~in1;
            B_ORN:    out = in0 | ~in1;
            B_XNOR:   out = ~(in0 ^ in1);
            B_CLZ:    out = {26'd0, clz_n};
            B_CTZ:    out = {26'd0, ctz_n};
            B_CPOP:   out = {26'd0, cpop_n};
            B_MAX:    out = lt  ? in1 : in0;
            B_MAXU:   out = ltu ? in1 : in0;
            B_MIN:    out = lt  ? in0 : in1;
            B_MINU:   out = ltu ? in0 : in1;
            B_SEXTB:  out = {{24{in0[7]}}, in0[7:0]};
            B_SEXTH:  out = {{16{in0[15]}}, in0[15:0]};
            B_ZEXTH:  out = {16'd0, in0[15:0]};
            B_ROL:    out = rot;
            B_ROR:    out = rot;
            B_ORCB:   out = {{8{|in0[31:24]}}, {8{|in0[23:16]}},
                             {8{|in0[15:8]}},  {8{|in0[7:0]}}};
            B_REV8:   out = {in0[7:0], in0[15:8], in0[23:16], in0[31:24]};
            B_SH1ADD: out = {in0[30:0], 1'b0} + in1;
            B_SH2ADD: out = {in0[29:0], 2'b0} + in1;
            B_SH3ADD: out = {in0[28:0], 3'b0} + in1;
            default:  out = 32'd0;
        endcase
    end
endmodule
