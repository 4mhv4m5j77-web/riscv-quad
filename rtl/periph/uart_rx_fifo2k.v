`timescale 1 ns / 1 ps
// 2 KiB receive FIFO for the UART, in block RAM. uart.v uses it when RX_2K is 1.
//
// qdata is the oldest byte while qvalid is high, and pop removes it. After a pop, or when a byte
// arrives in an empty FIFO, qvalid stays low for one or two cycles while the block RAM is read, so
// a low qvalid does not always mean that the FIFO is empty.
//
// A byte that arrives when the FIFO is full is dropped, and ovf_sticky goes high until reset.
module uart_rx_fifo2k (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       push,        // a byte has arrived
    input  wire [7:0] pdata,
    input  wire       pop,         // ignored while qvalid is low
    output wire [7:0] qdata,
    output wire       qvalid,
    output reg        ovf_sticky
);
    (* ram_style = "block" *) reg [7:0] mem [0:2047];
    reg [11:0] wr, rd;             // one extra bit tells full from empty
    wire empty = (wr == rd);
    wire full  = (wr[10:0] == rd[10:0]) && (wr[11] != rd[11]);

    always @(posedge clk) begin
        if (push && !full) mem[wr[10:0]] <= pdata;
    end

    // block RAM read port, one cycle late
    reg [7:0] bram_q;
    always @(posedge clk) bram_q <= mem[rd[10:0]];

    reg [7:0] head;
    reg       head_v;
    reg       fetch_p;             // bram_q holds the next head byte
    assign qdata  = head;
    assign qvalid = head_v;

    wire do_fetch = !empty && !fetch_p && (!head_v || pop);

    always @(posedge clk) begin
        if (!rst_n) begin
            wr         <= 12'd0;
            rd         <= 12'd0;
            head       <= 8'd0;
            head_v     <= 1'b0;
            fetch_p    <= 1'b0;
            ovf_sticky <= 1'b0;
        end else begin
            if (push) begin
                if (!full) wr <= wr + 12'd1;
                else       ovf_sticky <= 1'b1;
            end
            if (pop && head_v) head_v <= 1'b0;
            if (fetch_p) begin
                head    <= bram_q;
                head_v  <= 1'b1;
                fetch_p <= 1'b0;
            end else if (do_fetch) begin
                rd      <= rd + 12'd1;
                fetch_p <= 1'b1;
            end
        end
    end
endmodule
