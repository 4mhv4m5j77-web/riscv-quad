`timescale 1 ns / 1 ps
// Carries 16-byte line requests from the core clock to the DDR3 controller's clock (ui_clk), and
// read data back, through two asynchronous FIFOs.
//
// The core side handles one request at a time: accept it, answer it, wait until the answer is
// taken.
//   - A write is answered as soon as it is in the command FIFO, so several writes may still be on
//     their way to memory. The answer is registered because mem_arbiter2 does not look for one in
//     the cycle that issues the request.
//   - A read is answered when its line comes back.
// A read sees every write before it: both go through the command FIFO in order, and the DDR3
// controller is set to strict ordering (scripts/mig_arty.prj).
//
// Reset: when either clock domain goes into reset, both FIFO resets are asserted together
// (soc_mcore.v and soc_single.v make them). A request in flight is then dropped without an answer.
module ddr3_bridge (
    // core domain
    input  wire         clk,
    input  wire         rst,
    input  wire         fifo_rst_c_n,   // FIFO reset, released on clk
    // line port, from mem_arbiter2
    input  wire         req_val,
    output wire         req_rdy,
    input  wire         req_we,
    input  wire [31:4]  req_addr,
    input  wire [127:0] req_wline,
    output wire         resp_val,
    input  wire         resp_rdy,
    output wire [127:0] resp_rline,
    // ui domain
    input  wire         ui_clk,
    input  wire         fifo_rst_u_n,   // FIFO reset, released on ui_clk
    // memory port, to ddr3_mem
    output wire         mp_valid,
    output wire         mp_we,
    output wire [27:4]  mp_line,
    output wire [127:0] mp_wline,
    output wire [15:0]  mp_wen,
    input  wire         mp_ready,
    input  wire         mp_rvalid,
    input  wire [127:0] mp_rline,
    output wire         mp_rrdy
);
    // ---- command FIFO, core to DDR3: {write, addr[31:4], line}
    // addr[31:28] goes along but is not used on the other side.
    wire         cmd_full, cmd_empty;
    wire [156:0] cmd_rdata;
    wire         cmd_pop;

    // ---- response FIFO, DDR3 to core: read data only
    wire         rsp_full, rsp_empty;
    wire [127:0] rsp_rdata;
    wire         rsp_pop;

    // ---- core side
    reg          resp_val_r;
    reg  [127:0] resp_rline_r;
    reg          rd_wait_r;

    // This logic resets whenever the FIFOs do. Otherwise a reset of the DDR3 side alone could make
    // it answer a write that the FIFO lost, or wait for a read that will never come back.
    assign req_rdy    = fifo_rst_c_n && !resp_val_r && !rd_wait_r && !cmd_full;
    wire   req_fire   = req_val && req_rdy;
    assign resp_val   = resp_val_r;
    assign resp_rline = resp_rline_r;
    assign rsp_pop    = rd_wait_r && !rsp_empty;

    always @(posedge clk) begin
        if (rst || !fifo_rst_c_n) begin
            resp_val_r   <= 1'b0;
            resp_rline_r <= 128'b0;
            rd_wait_r    <= 1'b0;
        end else begin
            if (resp_val_r && resp_rdy)
                resp_val_r <= 1'b0;
            if (req_fire && req_we) begin
                resp_val_r   <= 1'b1;    // write: answer now
                resp_rline_r <= 128'b0;
            end
            if (req_fire && !req_we)
                rd_wait_r <= 1'b1;
            if (rsp_pop) begin
                resp_val_r   <= 1'b1;    // read: answer with the line
                resp_rline_r <= rsp_rdata;
                rd_wait_r    <= 1'b0;
            end
        end
    end

    afifo #(.W(157), .AW(2)) u_cmd_fifo (
        .wclk(clk), .wrst_n(fifo_rst_c_n),
        .w_en(req_fire), .w_data({req_we, req_addr, req_wline}),
        .w_full(cmd_full),
        .rclk(ui_clk), .rrst_n(fifo_rst_u_n),
        .r_en(cmd_pop), .r_data(cmd_rdata), .r_empty(cmd_empty)
    );

    afifo #(.W(128), .AW(2)) u_rsp_fifo (
        .wclk(ui_clk), .wrst_n(fifo_rst_u_n),
        .w_en(mp_rvalid && !rsp_full), .w_data(mp_rline),
        .w_full(rsp_full),
        .rclk(clk), .rrst_n(fifo_rst_c_n),
        .r_en(rsp_pop), .r_data(rsp_rdata), .r_empty(rsp_empty)
    );

    // ---- DDR3 side: show the oldest command, remove it when the memory accepts it
    wire [27:0] cmd_addr = cmd_rdata[155:128];
    assign mp_valid = !cmd_empty;
    assign mp_we    = cmd_rdata[156];
    assign mp_line  = cmd_addr[23:0];        // addr[27:4]
    assign mp_wline = cmd_rdata[127:0];
    assign mp_wen   = mp_we ? 16'hFFFF : 16'h0000;
    assign cmd_pop  = mp_valid && mp_ready;
    assign mp_rrdy  = !rsp_full;
endmodule
