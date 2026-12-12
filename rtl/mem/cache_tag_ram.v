`timescale 1 ns / 1 ps
// Tag RAM for one way of a cache: a RAM with one port, which becomes block RAM. It holds tags only;
// the valid, dirty and least-recently-used bits are flops in cache.v.
//
// rdata is registered: it shows the tag at addr one cycle later. The cache never uses rdata from a
// cycle that wrote, so a RAM that behaves differently there can be swapped in.
module cache_tag_ram #(
    parameter W     = 21,   // tag width
    parameter DEPTH = 128,  // tags (the cache sets this to its number of sets)
    parameter AW    = 7     // DEPTH <= 2**AW
) (
    input  wire          clk,
    input  wire          we,
    input  wire [AW-1:0] addr,
    input  wire [W-1:0]  wdata,
    output reg  [W-1:0]  rdata
);
    reg [W-1:0] mem [0:DEPTH-1];

    always @(posedge clk) begin
        if (we)
            mem[addr] <= wdata;
        rdata <= mem[addr];
    end
endmodule
