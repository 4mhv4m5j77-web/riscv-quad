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

    wire       cmp_sel  = (req_addr[7:5] == 3'd0);       // 0x00-0x1F
    wire       time_sel = (req_addr[7:3] == 5'b10000);   // 0x80-0x87
    wire [1:0] hart     = req_addr[4:3];
    wire       high     = req_addr[2];
    wire       fire     = req_val && req_rdy;
    assign req_rdy = !resp_val;

    genvar h;
    generate for (h = 0; h < 4; h = h + 1) begin : g_irq
        assign irq[h] = (mtime >= mtimecmp[h]);
    end endgenerate

    integer i;
    always @(posedge clk) begin
        if (rst) begin
            mtime <= 64'd0;
            for (i = 0; i < 4; i = i + 1) mtimecmp[i] <= 64'hFFFF_FFFF_FFFF_FFFF;
            resp_val   <= 1'b0;
            resp_rdata <= 32'd0;
        end else begin
            // count, except in a cycle that writes mtime
            if (!(fire && req_we && time_sel && (req_wstrb != 4'd0))) mtime <= mtime + 64'd1;

            if (fire) begin
                resp_val   <= 1'b1;
                resp_rdata <= 32'd0;
                if (!req_we) begin
                    if (cmp_sel)
                        resp_rdata <= high ? mtimecmp[hart][63:32] : mtimecmp[hart][31:0];
                    else if (time_sel)
                        resp_rdata <= high ? mtime[63:32] : mtime[31:0];
                end else begin
                    for (i = 0; i < 4; i = i + 1) begin
                        if (req_wstrb[i] && cmp_sel)
                            mtimecmp[hart][(high ? 32 : 0) + i*8 +: 8] <= req_wdata[i*8 +: 8];
                        if (req_wstrb[i] && time_sel)
                            mtime[(high ? 32 : 0) + i*8 +: 8] <= req_wdata[i*8 +: 8];
                    end
                end
            end else if (resp_rdy) begin
                resp_val <= 1'b0;
            end
        end
    end
endmodule
