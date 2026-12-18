// Connect the device adapter to the UART for bus and serial checks.
`timescale 1 ns / 1 ps
module uart_adapter_tb_top #(
    parameter CLK_DIV = 4096, RX_2K = 0, IRQ = 0
) (
    input  wire        clk,
    input  wire        rst,
    input  wire        req_val,
    output wire        req_rdy,
    input  wire        req_we,
    input  wire [3:0]  req_addr,
    input  wire [31:0] req_wdata,
    input  wire [3:0]  req_wstrb,
    output wire        resp_val,
    input  wire        resp_rdy,
    output wire [31:0] resp_rdata,
    input  wire        rx,
    output wire        tx, irq,
    output wire        monitor_sel,
    output wire        monitor_ready
);
    wire        uart_sel, uart_ready;
    wire [3:0]  uart_wstrb, uart_addr;
    wire [31:0] uart_wdata, uart_rdata;

    assign monitor_sel   = uart_sel;
    assign monitor_ready = uart_ready;

    uart_adapter u_adapter (
        .clk(clk), .rst(rst),
        .req_val(req_val), .req_rdy(req_rdy),
        .req_we(req_we), .req_addr(req_addr),
        .req_wdata(req_wdata), .req_wstrb(req_wstrb),
        .resp_val(resp_val), .resp_rdy(resp_rdy),
        .resp_rdata(resp_rdata),
        .sel(uart_sel), .ready(uart_ready),
        .wstrb(uart_wstrb), .addr(uart_addr),
        .wdata(uart_wdata), .rdata(uart_rdata)
    );

    uart #(.CLK_DIV(CLK_DIV), .RX_2K(RX_2K), .IRQ(IRQ)) u_uart (
        .clk(clk), .rst_n(!rst),
        .sel(uart_sel), .ready(uart_ready),
        .wstrb(uart_wstrb), .addr(uart_addr),
        .wdata(uart_wdata), .rdata(uart_rdata),
        .irq(irq), .tx(tx), .rx(rx)
    );
endmodule
