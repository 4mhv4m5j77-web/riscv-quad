`timescale 1 ns / 1 ps
// Block RAM with 128-bit lines and a val/rdy port: the boot RAM and, in simulation, the stand-in
// for DDR3. One request at a time. The response comes the cycle after the request is accepted and
// is held until it is taken. A write gets a response too; ignore its data.
module bram_line #(
    parameter LINES = 1024,                  // 16 KiB
    parameter AW    = $clog2(LINES),
    // Hex file to start with, one 128-bit line per row (scripts/boot_hex.py makes it).
    // Empty: no file; a simulation fills mem itself.
    parameter INIT_FILE = ""
) (
    input  wire         clk,
    input  wire         rst,

    input  wire         req_val,
    output wire         req_rdy,
    input  wire         req_we,
    input  wire [AW-1:0] req_line,
    input  wire [127:0] req_wline,

    output wire         resp_val,
    input  wire         resp_rdy,
    output wire [127:0] resp_rline
);
    reg [127:0] mem [0:LINES-1];

    generate if (INIT_FILE != "") begin : g_init
        initial $readmemh(INIT_FILE, mem);
    end endgenerate

    reg         pend_r;
    reg [127:0] rdata_r;

    assign req_rdy  = !pend_r || resp_rdy;   // also when the response is being taken
    assign resp_val = pend_r;
    assign resp_rline = rdata_r;

    wire req_fire = req_val && req_rdy;

    always @(posedge clk) begin
        if (rst) begin
            pend_r <= 1'b0;
        end else begin
            if (req_fire) begin
                pend_r  <= 1'b1;
                rdata_r <= mem[req_line];
                if (req_we) mem[req_line] <= req_wline;
            end else if (resp_val && resp_rdy) begin
                pend_r <= 1'b0;
            end
        end
    end
endmodule
