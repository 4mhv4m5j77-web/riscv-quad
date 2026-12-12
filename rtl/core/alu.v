`timescale 1 ns / 1 ps
// alu - the integer ALU, combinational. core.v decodes an instruction into `fn`. The eq, lt and
// ltu outputs compare the two operands whatever `fn` is; branches use them.
module alu (
    input  wire [31:0] in0,
    input  wire [31:0] in1,
    input  wire [3:0]  fn,
    output reg  [31:0] out,
    output wire        eq,
    output wire        lt,
    output wire        ltu
);
    // function codes (core.v has the same list)
    localparam [3:0] FN_ADD  = 4'd0;
    localparam [3:0] FN_SUB  = 4'd1;
    localparam [3:0] FN_AND  = 4'd2;
    localparam [3:0] FN_OR   = 4'd3;
    localparam [3:0] FN_XOR  = 4'd4;
    localparam [3:0] FN_SLT  = 4'd5;
    localparam [3:0] FN_SLTU = 4'd6;
    localparam [3:0] FN_SLL  = 4'd7;
    localparam [3:0] FN_SRL  = 4'd8;
    localparam [3:0] FN_SRA  = 4'd9;
    localparam [3:0] FN_CP0  = 4'd10;  // pass in0 (the address of an atomic)
    localparam [3:0] FN_CP1  = 4'd11;  // pass in1 (lui)

    // Compare tree. A branch result feeds the long redirect path, so this is a tree of nibble
    // compares and not the carry chain that a plain 32-bit == or < would become. When the two
    // sign bits are equal, the signed compare is the same as the unsigned one.
    wire [7:0] nib_lt, nib_eq;
    genvar gi;
    generate
        for (gi = 0; gi < 8; gi = gi + 1) begin : g_nib
            assign nib_lt[gi] = in0[gi*4 +: 4] < in1[gi*4 +: 4];
            assign nib_eq[gi] = in0[gi*4 +: 4] == in1[gi*4 +: 4];
        end
    endgenerate
    wire [3:0] byt_lt = { nib_lt[7] | (nib_eq[7] & nib_lt[6]),
                          nib_lt[5] | (nib_eq[5] & nib_lt[4]),
                          nib_lt[3] | (nib_eq[3] & nib_lt[2]),
                          nib_lt[1] | (nib_eq[1] & nib_lt[0]) };
    wire [3:0] byt_eq = { nib_eq[7] & nib_eq[6], nib_eq[5] & nib_eq[4],
                          nib_eq[3] & nib_eq[2], nib_eq[1] & nib_eq[0] };
    wire [1:0] hw_lt  = { byt_lt[3] | (byt_eq[3] & byt_lt[2]),
                          byt_lt[1] | (byt_eq[1] & byt_lt[0]) };
    wire [1:0] hw_eq  = { byt_eq[3] & byt_eq[2], byt_eq[1] & byt_eq[0] };
    assign ltu = hw_lt[1] | (hw_eq[1] & hw_lt[0]);
    assign eq  = hw_eq[1] & hw_eq[0];
    assign lt  = (in0[31] ^ in1[31]) ? in0[31] : ltu;

    always @(*) begin
        case (fn)
            FN_ADD:  out = in0 + in1;
            FN_SUB:  out = in0 - in1;
            FN_AND:  out = in0 & in1;
            FN_OR:   out = in0 | in1;
            FN_XOR:  out = in0 ^ in1;
            FN_SLT:  out = {31'd0, lt};
            FN_SLTU: out = {31'd0, ltu};
            FN_SLL:  out = in0 << in1[4:0];
            FN_SRL:  out = in0 >> in1[4:0];
            FN_SRA:  out = $signed(in0) >>> in1[4:0];
            FN_CP0:  out = in0;
            FN_CP1:  out = in1;
            default: out = 32'd0;
        endcase
    end
endmodule
