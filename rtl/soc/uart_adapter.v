`timescale 1 ns / 1 ps
// uart_adapter - connects the valid/ready peripheral bus to uart.v's sel/ready bus.
//
// The UART acts, by taking a byte to send or giving up a received one, whenever sel is high and
// its ready is low. Holding sel would make it act again, so each request raises sel for one cycle:
//
//   IDLE    accept a request and register it
//   SEL     raise sel; the UART acts
//   WAIT    the UART raises ready; register the data it read
//   RESP    hold the response until it is taken
//   BUBBLE  one idle cycle
//
// Writes get a response too. If the UART's transmit FIFO is full it drops the byte, and nothing
// here says so: software must check the UART's status register before it sends.
module uart_adapter (
    input  wire        clk,
    input  wire        rst,

    // peripheral bus
    input  wire        req_val,
    output wire        req_rdy,
    input  wire        req_we,
    input  wire [3:0]  req_addr,       // byte offset within the UART's 16 bytes
    input  wire [31:0] req_wdata,
    input  wire [3:0]  req_wstrb,
    output wire        resp_val,
    input  wire        resp_rdy,
    output wire [31:0] resp_rdata,

    // uart.v
    output wire        sel,
    input  wire        ready,
    output wire [3:0]  wstrb,
    output wire [3:0]  addr,
    output wire [31:0] wdata,
    input  wire [31:0] rdata
);
    localparam [2:0] S_IDLE = 3'd0, S_SEL = 3'd1, S_WAIT = 3'd2,
                     S_RESP = 3'd3, S_BUBBLE = 3'd4;
    reg [2:0]  state_r;
    reg [3:0]  addr_r, wstrb_r;
    reg [31:0] wdata_r, rdata_r;

    assign req_rdy    = (state_r == S_IDLE);
    assign sel        = (state_r == S_SEL);
    assign addr       = addr_r;
    assign wdata      = wdata_r;
    assign wstrb      = req_we_r ? wstrb_r : 4'b0000;  // uart.v takes nonzero as a write
    assign resp_val   = (state_r == S_RESP);
    assign resp_rdata = rdata_r;
    reg        req_we_r;

    always @(posedge clk) begin
        if (rst) begin
            state_r <= S_IDLE;
            addr_r  <= 4'd0; wstrb_r <= 4'd0;
            wdata_r <= 32'd0; rdata_r <= 32'd0;
            req_we_r <= 1'b0;
        end else begin
            case (state_r)
                S_IDLE: if (req_val) begin
                    addr_r   <= req_addr;
                    wstrb_r  <= req_wstrb;
                    wdata_r  <= req_wdata;
                    req_we_r <= req_we;
                    state_r  <= S_SEL;
                end
                S_SEL:  state_r <= S_WAIT;
                S_WAIT: if (ready) begin
                    rdata_r <= rdata;
                    state_r <= S_RESP;
                end
                S_RESP: if (resp_rdy) state_r <= S_BUBBLE;
                default: state_r <= S_IDLE;          // S_BUBBLE
            endcase
        end
    end
endmodule
