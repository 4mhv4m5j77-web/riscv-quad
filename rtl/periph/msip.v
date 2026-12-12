`timescale 1 ns / 1 ps
// msip - software interrupts: lets one core interrupt another. One register for each core, at
// 4 x its number. Bit 0 is that core's software interrupt request, and any core may set or clear it.
// The other bits, and every other offset, read 0 and ignore writes.
//
// Bus: a request is accepted only when no response is waiting. Every request gets one response,
// writes too (their data means nothing).
module msip (
    input  wire        clk,
    input  wire        rst,
    // peripheral bus
    input  wire        req_val,
    output wire        req_rdy,
    input  wire        req_we,
    input  wire [7:0]  req_addr,       // byte offset
    input  wire [31:0] req_wdata,
    input  wire [3:0]  req_wstrb,
    output reg         resp_val,
    input  wire        resp_rdy,
    output reg  [31:0] resp_rdata,
    // interrupt requests, one per core
    output wire [3:0]  irq
);
    reg  [3:0] msip_r;
    wire       sel  = (req_addr[7:4] == 4'd0);
    wire [1:0] hart = req_addr[3:2];
    wire       fire = req_val && req_rdy;
    assign req_rdy = !resp_val;
    assign irq     = msip_r;

    always @(posedge clk) begin
        if (rst) begin
            msip_r     <= 4'd0;
            resp_val   <= 1'b0;
            resp_rdata <= 32'd0;
        end else if (fire) begin
            resp_val   <= 1'b1;
            resp_rdata <= (sel && !req_we) ? {31'd0, msip_r[hart]} : 32'd0;
            if (sel && req_we && req_wstrb[0]) msip_r[hart] <= req_wdata[0];
        end else if (resp_rdy) begin
            resp_val   <= 1'b0;
        end
    end
endmodule
