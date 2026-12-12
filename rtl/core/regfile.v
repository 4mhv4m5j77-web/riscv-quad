`timescale 1 ns / 1 ps
// regfile - 32 x 32 registers, two combinational read ports, one write port. x0 is not stored: it
// reads as zero and a write to it is dropped. A read does not see a write in the same cycle;
// core.v bypasses that value from W. The registers are not reset.
module regfile (
    input  wire        clk,
    input  wire        wen,
    input  wire [4:0]  waddr,
    input  wire [31:0] wdata,
    input  wire [4:0]  raddr0,
    output wire [31:0] rdata0,
    input  wire [4:0]  raddr1,
    output wire [31:0] rdata1
);
    reg [31:0] rf [31:1];

    assign rdata0 = (raddr0 == 5'd0) ? 32'd0 : rf[raddr0];
    assign rdata1 = (raddr1 == 5'd0) ? 32'd0 : rf[raddr1];

    always @(posedge clk) begin
        if (wen && (waddr != 5'd0))
            rf[waddr] <= wdata;
    end
endmodule
