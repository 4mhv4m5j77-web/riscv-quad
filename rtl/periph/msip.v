`timescale 1 ns / 1 ps
// msip - software interrupts: lets one core interrupt another. One register for each core, at
// 4 x its number. Bit 0 is that core's software interrupt request, and any core may set or clear it.
// A write changes bit 0 only when its byte-0 strobe is set. The other bits, and offsets 0x10 and
// above, read 0 and ignore writes.
//
// Bus: a request is accepted only when no response is waiting. Every request gets one response,
// writes too (their data means nothing). A read takes its value when the request is accepted.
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
    // interrupt requests, one per core, straight from the register bits
    output wire [3:0]  irq
);
    reg  [3:0] msip_r;
    wire       reg_sel = (req_addr[7:4] == 4'd0);
    wire [1:0] hart    = req_addr[3:2];
    assign req_rdy = !resp_val;
    wire fire = req_val && req_rdy;
    assign irq = msip_r;
    // The core has already checked alignment, and only bit 0 of byte 0 is writable.
    wire unused_req = (|req_addr[1:0]) ^ (^req_wdata[31:1]) ^ (^req_wstrb[3:1]);
    always @(posedge clk) begin
        if (rst) begin
            msip_r     <= 4'd0;
            resp_val   <= 1'b0;
            resp_rdata <= 32'd0;
        end else begin
            if (resp_val && resp_rdy) resp_val <= 1'b0;
            if (fire) begin
                resp_val   <= 1'b1;
                resp_rdata <= 32'd0;
                if (req_we) begin
                    if (reg_sel && req_wstrb[0])
                        msip_r[hart] <= req_wdata[0];
                end else if (reg_sel) begin
                    resp_rdata <= {31'd0, msip_r[hart]};
                end
            end
        end
    end
endmodule
