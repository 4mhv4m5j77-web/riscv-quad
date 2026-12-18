`timescale 1 ns / 1 ps
// mtimer - a 64-bit clock that counts core clock cycles, and an alarm for each core.
//
//   0x00 + 8 x core   mtimecmp, low half    that core's alarm time
//   0x04 + 8 x core   mtimecmp, high half
//   0x80, 0x84        mtime, low and high half
//
// A core's timer interrupt request is on while mtime >= its mtimecmp. After a reset every alarm is
// as far off as it can be. All registers can be read and written, a byte at a time if need be. In
// the cycle that writes a part of mtime, the rest of it does not count.
// Any other offset reads 0 and ignores writes.
//
// Bus: a request is accepted only when no response is waiting. Every request gets one response,
// writes too (their data means nothing).
module mtimer (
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
    reg [63:0] mtime;
    reg [63:0] mtimecmp [0:3];
    wire [5:0] word_addr = req_addr[7:2];
    wire cmp_sel = (word_addr < 6'd8);
    wire time_sel = (word_addr == 6'd32 || word_addr == 6'd33);
    wire [1:0] hart = req_addr[4:3];
    wire hi = req_addr[2];
    assign req_rdy = !resp_val;
    wire fire = req_val && req_rdy;
    genvar h;
    generate for (h=0; h<4; h=h+1) begin : g_irq
        assign irq[h] = (mtime >= mtimecmp[h]);
    end endgenerate
    // The core has already checked alignment.
    wire unused_addr = |req_addr[1:0];
    integer i, lane;
    always @(posedge clk) begin
        if (rst) begin
            mtime <= 64'd0;
            for (i=0; i<4; i=i+1) mtimecmp[i] <= 64'hffff_ffff_ffff_ffff;
            resp_val <= 1'b0;
            resp_rdata <= 32'd0;
        end else begin
            mtime <= mtime + 64'd1;
            if (resp_val && resp_rdy) resp_val <= 1'b0;
            if (fire) begin
                resp_val <= 1'b1;
                resp_rdata <= 32'd0;
                if (req_we) begin
                    if (time_sel && |req_wstrb) begin
                        // Hold all of mtime, so that the bytes written win and the others
                        // keep their value, whatever the carry would have done.
                        mtime <= mtime;
                        for (lane=0; lane<4; lane=lane+1)
                            if (req_wstrb[lane])
                                mtime[(hi ? 32 : 0)+lane*8 +: 8] <= req_wdata[lane*8 +: 8];
                    end else if (cmp_sel) begin
                        for (lane=0; lane<4; lane=lane+1)
                            if (req_wstrb[lane])
                                mtimecmp[hart][(hi ? 32 : 0)+lane*8 +: 8] <= req_wdata[lane*8 +: 8];
                    end
                end else if (cmp_sel) begin
                    resp_rdata <= hi ? mtimecmp[hart][63:32] : mtimecmp[hart][31:0];
                end else if (time_sel) begin
                    resp_rdata <= hi ? mtime[63:32] : mtime[31:0];
                end
            end
        end
    end
endmodule
