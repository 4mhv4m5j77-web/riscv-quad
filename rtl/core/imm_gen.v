`timescale 1 ns / 1 ps
// imm_gen - extracts and extends the immediate. core.v decodes imm_type.
module imm_gen (
    input  wire [31:7] inst,   // bits [6:0] are the opcode
    input  wire [2:0]  imm_type,
    output reg  [31:0] imm
);
    localparam [2:0] IMM_I = 3'd0;
    localparam [2:0] IMM_S = 3'd1;
    localparam [2:0] IMM_B = 3'd2;
    localparam [2:0] IMM_U = 3'd3;
    localparam [2:0] IMM_J = 3'd4;
    localparam [2:0] IMM_Z = 3'd5;  // CSR immediate (the rs1 field), zero-extended

    always @(*) begin
        case (imm_type)
            IMM_I: imm = {{21{inst[31]}}, inst[30:20]};
            IMM_S: imm = {{21{inst[31]}}, inst[30:25], inst[11:7]};
            IMM_B: imm = {{20{inst[31]}}, inst[7], inst[30:25], inst[11:8], 1'b0};
            IMM_U: imm = {inst[31:12], 12'd0};
            IMM_J: imm = {{12{inst[31]}}, inst[19:12], inst[20], inst[30:21], 1'b0};
            IMM_Z: imm = {27'd0, inst[19:15]};
            default: imm = 32'd0;
        endcase
    end
endmodule
