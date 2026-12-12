`timescale 1 ns / 1 ps
// bext_lzc32 - count leading zeros (0 to 32), as a tree. Each node has z (all its bits are zero)
// and c (its count of leading zeros, meaningful only if z = 0). A parent takes its left child's
// count; if that child is all zero, it takes the right child's count plus the left child's width.
module bext_lzc32 (
    input  wire [31:0] v,
    output wire [5:0]  n
);
    wire [15:0] z2;  wire [15:0] c2;    // 16 pairs,  1-bit count
    wire [7:0]  z4;  wire [15:0] c4;    //  8 nibbles, 2-bit count
    wire [3:0]  z8;  wire [11:0] c8;    //  4 bytes,   3-bit count
    wire [1:0]  z16; wire [7:0]  c16;   //  2 halves,  4-bit count
    genvar g;
    generate
        for (g = 0; g < 16; g = g + 1) begin : g_l2     // pair g = bits [31-2g : 30-2g]
            assign z2[g] = !v[31-2*g] && !v[30-2*g];
            assign c2[g] = !v[31-2*g];
        end
        for (g = 0; g < 8; g = g + 1) begin : g_l4
            assign z4[g] = z2[2*g] && z2[2*g+1];
            assign c4[2*g +: 2] = z2[2*g] ? {1'b1, c2[2*g+1]} : {1'b0, c2[2*g]};
        end
        for (g = 0; g < 4; g = g + 1) begin : g_l8
            assign z8[g] = z4[2*g] && z4[2*g+1];
            assign c8[3*g +: 3] = z4[2*g] ? {1'b1, c4[2*(2*g+1) +: 2]}
                                          : {1'b0, c4[2*(2*g) +: 2]};
        end
        for (g = 0; g < 2; g = g + 1) begin : g_l16
            assign z16[g] = z8[2*g] && z8[2*g+1];
            assign c16[4*g +: 4] = z8[2*g] ? {1'b1, c8[3*(2*g+1) +: 3]}
                                           : {1'b0, c8[3*(2*g) +: 3]};
        end
    endgenerate
    wire       z32 = z16[0] && z16[1];
    wire [4:0] c32 = z16[0] ? {1'b1, c16[4 +: 4]} : {1'b0, c16[0 +: 4]};
    assign n = z32 ? 6'd32 : {1'b0, c32};
endmodule
