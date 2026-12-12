`timescale 1 ns / 1 ps
// One 32-bit lane of cache data: a RAM with one port and byte write enables, which becomes block
// RAM. Each way of a cache has four of these side by side, 16 bytes wide.
//
// rdata is registered: it shows the word at addr one cycle later. The cache never uses rdata from
// a cycle that wrote, so a RAM that behaves differently there can be swapped in.
module cache_data_ram #(
    parameter DEPTH = 512,  // words (the cache sets this to its number of sets)
    parameter AW    = 9     // DEPTH <= 2**AW
) (
    input  wire          clk,
    input  wire [3:0]    we,     // one bit per byte
    input  wire [AW-1:0] addr,
    input  wire [31:0]   wdata,
    output reg  [31:0]   rdata
);
    reg [31:0] mem [0:DEPTH-1];

    always @(posedge clk) begin
        if (we[0]) mem[addr][7:0]   <= wdata[7:0];
        if (we[1]) mem[addr][15:8]  <= wdata[15:8];
        if (we[2]) mem[addr][23:16] <= wdata[23:16];
        if (we[3]) mem[addr][31:24] <= wdata[31:24];
        rdata <= mem[addr];
    end
endmodule
