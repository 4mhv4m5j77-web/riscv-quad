`timescale 1 ns / 1 ps
// div_rest - restoring divider, one quotient bit per cycle, one division at a time. Every division
// takes the full 32 steps, even a division by zero.
//
// It divides absolute values and fixes the signs at the end: the quotient is negative if the signs
// of the operands differ, and the remainder has the sign of the dividend. The special cases:
//   x / 0      quotient all ones, remainder x (chosen at the end, by `bypass`)
//   MIN / -1   quotient MIN, remainder 0 (comes out right by itself)
module div_rest (
    input  wire        clk,
    input  wire        rst,

    input  wire        req_val,
    output wire        req_rdy,
    input  wire [1:0]  req_fn,     // 0=div 1=divu 2=rem 3=remu (funct3[1:0])
    input  wire [31:0] req_a,      // dividend (rs1)
    input  wire [31:0] req_b,      // divisor  (rs2)

    output wire        resp_val,
    input  wire        resp_rdy,
    output wire [31:0] resp_result
);
    localparam [1:0] S_IDLE = 2'd0, S_RUN = 2'd1, S_DONE = 2'd2;

    reg [1:0]  state;
    reg [31:0] rem;      // partial remainder
    reg [31:0] quo;      // dividend shifts out at the top, quotient shifts in below
    reg [31:0] dvs;      // |divisor|
    reg [4:0]  cnt;
    reg        q_neg, r_neg;
    reg        want_rem; // rem or remu
    reg        bypass;   // division by zero: fixed result
    reg [31:0] a_raw;

    wire signed_op = (req_fn == 2'd0) || (req_fn == 2'd2);
    wire a_neg = req_a[31] && signed_op;
    wire b_neg = req_b[31] && signed_op;
    wire [31:0] a_abs = a_neg ? (~req_a + 32'd1) : req_a;
    wire [31:0] b_abs = b_neg ? (~req_b + 32'd1) : req_b;

    assign req_rdy  = (state == S_IDLE);
    assign resp_val = (state == S_DONE);

    // trial subtraction; bit 32 is the borrow
    wire [32:0] rem_sh = {rem, quo[31]};
    wire [32:0] diff   = rem_sh - {1'b0, dvs};
    wire        ge     = ~diff[32];

    wire [31:0] q_fix = q_neg ? (~quo + 32'd1) : quo;
    wire [31:0] r_fix = r_neg ? (~rem + 32'd1) : rem;
    assign resp_result = bypass
        ? (want_rem ? a_raw : 32'hFFFF_FFFF)
        : (want_rem ? r_fix : q_fix);

    always @(posedge clk) begin
        if (rst) begin
            state <= S_IDLE;
            rem <= 32'd0; quo <= 32'd0; dvs <= 32'd0; cnt <= 5'd0;
            q_neg <= 1'b0; r_neg <= 1'b0; want_rem <= 1'b0;
            bypass <= 1'b0; a_raw <= 32'd0;
        end else begin
            case (state)
                S_IDLE: if (req_val) begin
                    want_rem <= req_fn[1];
                    a_raw <= req_a;
                    bypass <= (req_b == 32'd0);
                    rem    <= 32'd0;
                    quo    <= a_abs;
                    dvs    <= b_abs;
                    cnt    <= 5'd31;
                    q_neg  <= a_neg ^ b_neg;
                    r_neg  <= a_neg;
                    state  <= S_RUN;
                end
                S_RUN: begin
                    rem <= ge ? diff[31:0] : rem_sh[31:0];
                    quo <= {quo[30:0], ge};
                    cnt <= cnt - 5'd1;
                    if (cnt == 5'd0) state <= S_DONE;
                end
                default: if (resp_rdy) state <= S_IDLE;  // S_DONE
            endcase
        end
    end
endmodule
