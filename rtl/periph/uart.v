`timescale 1 ns / 1 ps
// UART: 8 data bits, no parity, one stop bit. The baud rate is clk / CLK_DIV.
//
// Registers:
//   +0x0 DATA  write: send a byte, through a 16-byte FIFO; dropped if the FIFO is full
//              read: the oldest byte received, or 0 if there is none
//   +0x4 STAT  bit 0: tx_full
//              bit 1: rx_empty
//              bit 2: tx_idle, everything has been sent
//              bit 3: rx_ovf, a received byte was lost (until reset; always 0 if RX_2K = 0)
//   +0x8 IE    interrupt enables. bit 0: a byte can be read; bit 1: the transmit FIFO is empty
//   +0xC IP    read-only: the same two bits, true now
// The interrupt request is on while an enabled bit of IP is set. IE and IP exist only with IRQ = 1
// (the four-core chip); with IRQ = 0 (the one-core chip) both read 0, ignore writes, and irq is 0.
// Received bytes wait in a FIFO of 2 KiB (RX_2K = 1) or 16 bytes (RX_2K = 0). A byte that arrives
// when it is full is lost.
//
// Bus: the access happens in the first cycle of sel, and ready pulses in the next one. If sel is
// still high after that the access happens again, so uart_adapter.v raises it for one cycle only.
// Any wstrb bit makes the access a write.
module uart #(
    parameter CLK_DIV = 868,           // 100 MHz / 115200 baud
    parameter RX_2K   = 0,             // 1: 2 KiB receive FIFO, 0: 16 bytes
    parameter IRQ     = 0              // 1: the IE and IP registers and the interrupt request
) (
    input  wire        clk,
    input  wire        rst_n,
    // bus
    input  wire        sel,
    output reg         ready,
    input  wire [3:0]  wstrb,
    input  wire [3:0]  addr,           // byte offset
    input  wire [31:0] wdata,
    output reg  [31:0] rdata,
    // pins
    output wire        tx,
    input  wire        rx,
    output wire        irq             // interrupt request
);
    // ---- transmit FIFO
    reg [7:0] txf [0:15];
    reg [4:0] txf_wr, txf_rd;
    wire       txf_empty = (txf_wr == txf_rd);
    wire       txf_full  = (txf_wr[3:0] == txf_rd[3:0]) && (txf_wr[4] != txf_rd[4]);

    // The bit-time counters are 16 bits wide, so CLK_DIV can be at most 65536.
    localparam [31:0] DIVCNT_MAX32  = CLK_DIV - 1;
    localparam [31:0] DIVCNT_HALF32 = (CLK_DIV / 2) - 1;
    localparam [15:0] DIVCNT_MAX  = DIVCNT_MAX32[15:0];
    localparam [15:0] DIVCNT_HALF = DIVCNT_HALF32[15:0];
    initial begin
        if (CLK_DIV < 2 || CLK_DIV > 65536) begin
            $display("uart: CLK_DIV %0d outside the 16-bit counter range", CLK_DIV);
            $finish;
        end
    end

    // ---- transmitter
    reg [9:0]  tx_shift;
    reg [3:0]  tx_bits;                // bits remaining
    reg [15:0] tx_divcnt;
    wire       tx_busy = (tx_bits != 4'd0);
    assign tx = tx_busy ? tx_shift[0] : 1'b1;

    // ---- receiver
    // two-flop synchronizer for the incoming line
    (* ASYNC_REG = "TRUE" *) reg rx_m, rx_s;
    always @(posedge clk) begin
        rx_m <= rx;
        rx_s <= rx_m;
    end

    reg [7:0]  rx_shift;
    reg [3:0]  rx_bits;                // 0 idle, 1 start bit, 2-9 data, 10 stop bit
    reg [15:0] rx_divcnt;

    // ---- bus
    wire bus_fire  = sel && !ready;
    wire is_write  = (wstrb != 4'b0000);
    wire reg_data  = (addr[3:2] == 2'd0);
    wire reg_stat  = (addr[3:2] == 2'd1);
    wire reg_ie    = (addr[3:2] == 2'd2);
    wire [1:0] ie_q, ip_q;             // 0 when IRQ = 0

    // ---- receive FIFO
    // A byte is complete in the middle of its stop bit. If the stop bit is not high, the byte is
    // dropped.
    wire rx_byte_done = (rx_bits == 4'd10) && (rx_divcnt == DIVCNT_MAX) && rx_s;
    wire rx_pop;                       // the bus takes a byte
    wire       rx_have;                // a byte is available to read
    wire [7:0] rx_head;                // that byte
    wire       rx_ovf;                 // STAT[3]

    // The 16-byte FIFO. With RX_2K = 1 nothing reads it, and synthesis removes it.
    reg [7:0] rxf [0:15];
    reg [4:0] rxf_wr, rxf_rd;
    wire      rxf_empty = (rxf_wr == rxf_rd);
    wire      rxf_full  = (rxf_wr[3:0] == rxf_rd[3:0]) && (rxf_wr[4] != rxf_rd[4]);
    always @(posedge clk) begin
        if (!rst_n) begin
            rxf_wr <= 5'd0;
            rxf_rd <= 5'd0;
        end else begin
            if (rx_byte_done && !rxf_full) begin
                rxf[rxf_wr[3:0]] <= rx_shift;
                rxf_wr           <= rxf_wr + 5'd1;
            end
            if (rx_pop) rxf_rd <= rxf_rd + 5'd1;
        end
    end

    generate if (RX_2K != 0) begin : g_rx2k
        uart_rx_fifo2k u_rxf2k (
            .clk        (clk),
            .rst_n      (rst_n),
            .push       (rx_byte_done),
            .pdata      (rx_shift),
            .pop        (rx_pop),
            .qdata      (rx_head),
            .qvalid     (rx_have),
            .ovf_sticky (rx_ovf)
        );
    end else begin : g_rx16
        assign rx_have = !rxf_empty;
        assign rx_head = rxf[rxf_rd[3:0]];
        assign rx_ovf  = 1'b0;
    end endgenerate

    assign rx_pop = bus_fire && !is_write && reg_data && rx_have;

    // ---- interrupt request
    generate if (IRQ != 0) begin : g_irq
        reg [1:0] ie_r;
        always @(posedge clk) begin
            if (!rst_n)
                ie_r <= 2'd0;
            else if (bus_fire && is_write && reg_ie && wstrb[0])
                ie_r <= wdata[1:0];
        end
        assign ie_q = ie_r;
        assign ip_q = {txf_empty, rx_have};
        assign irq  = |(ie_r & ip_q);
    end else begin : g_noirq
        assign ie_q = 2'd0;
        assign ip_q = 2'd0;
        assign irq  = 1'b0;
    end endgenerate

    always @(posedge clk) begin
        if (!rst_n) begin
            ready     <= 1'b0;
            txf_wr    <= 5'd0;
            txf_rd    <= 5'd0;
            tx_bits   <= 4'd0;
            tx_divcnt <= 16'd0;
            tx_shift  <= 10'h3FF;
            rx_bits   <= 4'd0;
            rx_divcnt <= 16'd0;
            rx_shift  <= 8'd0;
            rdata     <= 32'd0;
        end else begin
            ready <= 1'b0;

            // ---- bus
            if (bus_fire) begin
                ready <= 1'b1;
                rdata <= 32'd0;
                if (is_write) begin
                    if (reg_data && !txf_full) begin
                        txf[txf_wr[3:0]] <= wdata[7:0];
                        txf_wr           <= txf_wr + 5'd1;
                    end
                end else begin
                    if (reg_data) begin
                        if (rx_have) begin
                            rdata <= {24'd0, rx_head};
                        end
                    end else if (reg_stat) begin
                        rdata <= {28'd0,
                                  rx_ovf,                   // [3] rx_ovf
                                  (txf_empty && !tx_busy),  // [2] tx_idle
                                  !rx_have,                 // [1] rx_empty
                                  txf_full};                // [0] tx_full
                    end else if (reg_ie) begin
                        rdata <= {30'd0, ie_q};
                    end else begin
                        rdata <= {30'd0, ip_q};
                    end
                end
            end

            // ---- transmitter
            if (tx_busy) begin
                if (tx_divcnt == DIVCNT_MAX) begin
                    tx_divcnt <= 16'd0;
                    tx_shift  <= {1'b1, tx_shift[9:1]};
                    tx_bits   <= tx_bits - 4'd1;
                end else begin
                    tx_divcnt <= tx_divcnt + 16'd1;
                end
            end else if (!txf_empty) begin
                tx_shift  <= {1'b1, txf[txf_rd[3:0]], 1'b0};  // stop, data[7:0], start
                txf_rd    <= txf_rd + 5'd1;
                tx_bits   <= 4'd10;
                tx_divcnt <= 16'd0;
            end

            // ---- receiver
            if (rx_bits == 4'd0) begin
                if (!rx_s) begin                   // the line went low
                    rx_bits   <= 4'd1;
                    rx_divcnt <= 16'd0;
                end
            end else if (rx_bits == 4'd1) begin    // middle of the start bit
                if (rx_divcnt == DIVCNT_HALF) begin
                    rx_divcnt <= 16'd0;
                    if (!rx_s) rx_bits <= 4'd2;    // still low: a start bit
                    else       rx_bits <= 4'd0;    // glitch
                end else begin
                    rx_divcnt <= rx_divcnt + 16'd1;
                end
            end else if (rx_bits <= 4'd9) begin    // data bits, lowest first
                if (rx_divcnt == DIVCNT_MAX) begin
                    rx_divcnt <= 16'd0;
                    rx_shift  <= {rx_s, rx_shift[7:1]};
                    rx_bits   <= rx_bits + 4'd1;
                end else begin
                    rx_divcnt <= rx_divcnt + 16'd1;
                end
            end else begin                          // rx_bits == 10: stop bit
                if (rx_divcnt == DIVCNT_MAX) begin
                    rx_divcnt <= 16'd0;
                    rx_bits   <= 4'd0;
                    // rx_byte_done, above, puts the byte in the FIFO
                end else begin
                    rx_divcnt <= rx_divcnt + 16'd1;
                end
            end
        end
    end
endmodule
