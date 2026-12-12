`timescale 1 ns / 1 ps
// mul_iter - iterative multiplier, one multiplication at a time. Each step multiplies by the low
// four bits of what is left of operand B, or skips its low byte if that is zero, until nothing is
// left. The response comes 2 cycles after the request plus one per step: 2 for B = 0, 10 at worst.
//
// It multiplies absolute values and fixes the sign of the 64-bit product at the end. mul returns
// the low word, the others the high word.
module mul_iter (
    input  wire        clk,
    input  wire        rst,

    input  wire        req_val,
    output wire        req_rdy,
    input  wire [1:0]  req_fn,     // 0=mul 1=mulh 2=mulhsu 3=mulhu (funct3[1:0])
    input  wire [31:0] req_a,      // rs1
    input  wire [31:0] req_b,      // rs2

    output wire        resp_val,
    input  wire        resp_rdy,
    output wire [31:0] resp_result
);
    localparam [1:0] S_IDLE = 2'd0, S_RUN = 2'd1, S_DONE = 2'd2;

    reg [1:0]  state;
    reg [63:0] acc;      // running product (unsigned)
    reg [63:0] a_sh;     // |a| shifting left
    reg [31:0] b_sh;     // |b|, or b where it is unsigned, shifting right
    reg        negate;   // the product is negative
    reg [1:0]  fn_r;

    // mul, mulh: both signed; mulhsu: only a signed; mulhu: neither. (For mul it does not matter:
    // the low word is the same.)
    wire a_neg = req_a[31] && (req_fn != 2'd3);
    wire b_neg = req_b[31] && (req_fn == 2'd0 || req_fn == 2'd1);
    wire [31:0] a_abs = a_neg ? (~req_a + 32'd1) : req_a;
    wire [31:0] b_abs = b_neg ? (~req_b + 32'd1) : req_b;

    assign req_rdy  = (state == S_IDLE);
    assign resp_val = (state == S_DONE);

    // a_sh times the low four bits of b_sh
    wire [63:0] pp4 = (b_sh[0] ? a_sh        : 64'd0) + (b_sh[1] ? (a_sh << 1) : 64'd0)
                    + (b_sh[2] ? (a_sh << 2) : 64'd0) + (b_sh[3] ? (a_sh << 3) : 64'd0);
    wire [63:0] prod = negate ? (~acc + 64'd1) : acc;
    assign resp_result = (fn_r == 2'd0) ? prod[31:0] : prod[63:32];

    always @(posedge clk) begin
        if (rst) begin
            state <= S_IDLE;
            acc <= 64'd0; a_sh <= 64'd0; b_sh <= 32'd0;
            negate <= 1'b0; fn_r <= 2'd0;
        end else begin
            case (state)
                S_IDLE: if (req_val) begin
                    acc    <= 64'd0;
                    a_sh   <= {32'd0, a_abs};
                    b_sh   <= b_abs;
                    negate <= a_neg ^ b_neg;
                    fn_r   <= req_fn;
                    state  <= S_RUN;
                end
                S_RUN: begin
                    if (b_sh == 32'd0) begin
                        state <= S_DONE;
                    end else if (b_sh[7:0] == 8'd0) begin
                        // the low byte is zero: skip it
                        b_sh <= b_sh >> 8;
                        a_sh <= a_sh << 8;
                    end else begin
                        acc  <= acc + pp4;
                        b_sh <= b_sh >> 4;
                        a_sh <= a_sh << 4;
                    end
                end
                default: if (resp_rdy) state <= S_IDLE;  // S_DONE
            endcase
        end
    end
endmodule
