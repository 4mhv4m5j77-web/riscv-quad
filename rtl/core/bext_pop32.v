`timescale 1 ns / 1 ps
// bext_pop32 - count the ones (0 to 32), as an adder tree.
module bext_pop32 (
    input  wire [31:0] v,
    output wire [5:0]  n
);
    wire [31:0] p2;   // 16 x 2-bit
    wire [23:0] p4;   //  8 x 3-bit
    wire [15:0] p8;   //  4 x 4-bit
    wire [9:0]  p16;  //  2 x 5-bit
    genvar g;
    generate
        for (g = 0; g < 16; g = g + 1) begin : g_p2
            assign p2[2*g +: 2] = {1'b0, v[2*g]} + {1'b0, v[2*g+1]};
        end
        for (g = 0; g < 8; g = g + 1) begin : g_p4
            assign p4[3*g +: 3] = {1'b0, p2[2*(2*g) +: 2]} + {1'b0, p2[2*(2*g+1) +: 2]};
        end
        for (g = 0; g < 4; g = g + 1) begin : g_p8
            assign p8[4*g +: 4] = {1'b0, p4[3*(2*g) +: 3]} + {1'b0, p4[3*(2*g+1) +: 3]};
        end
        for (g = 0; g < 2; g = g + 1) begin : g_p16
            assign p16[5*g +: 5] = {1'b0, p8[4*(2*g) +: 4]} + {1'b0, p8[4*(2*g+1) +: 4]};
        end
    endgenerate
    assign n = {1'b0, p16[0 +: 5]} + {1'b0, p16[5 +: 5]};
endmodule
