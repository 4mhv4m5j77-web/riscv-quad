`timescale 1 ns / 1 ps
// soc_ctrl - the chip's control registers, at 0xF000_0100.
//
//   0x00       VERSION       read-only   the VERSION parameter
//   0x04       NUM_CORES     read-only   the NUM_CORES parameter
//   0x08       SIM_EXIT      read/write  a write ends the simulation with this code; on the
//                                        board it only stores the value
//   0x10-0x1C  commit count  read-only   instructions completed by core 0, 1, 2, 3
//   0x80       GPIO_LED      read/write  bits [3:0] drive the LEDs
//   0x84       CALIB_STATUS  read-only   bit 0 = DDR3 is ready; 0 if P_CALIB_EN=0
//
// Any other offset reads 0 and ignores writes. The counters wrap at 2^32.
//
// A request is accepted only when no response is waiting. Every request gets one response, writes
// too (their data means nothing). we = 1 exactly when wstrb is not zero.
module soc_ctrl #(
    parameter [31:0] VERSION   = 32'h0000_0002,
    parameter [31:0] NUM_CORES = 32'd4,
    parameter        P_CALIB_EN = 0    // 1 = CALIB_STATUS exists
) (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        calib_status,   // DDR3 is ready

    // peripheral bus
    input  wire        req_val,
    output wire        req_rdy,
    input  wire        req_we,
    input  wire [7:0]  req_addr,    // byte offset in this block; bits [1:0] are ignored
    input  wire [31:0] req_wdata,
    input  wire [3:0]  req_wstrb,
    output wire        resp_val,
    input  wire        resp_rdy,
    output wire [31:0] resp_rdata,

    // SIM_EXIT: val is high for one cycle, when the new code appears
    output reg         sim_exit_val,
    output reg  [31:0] sim_exit_code,

    input  wire [3:0]  commit_pulse,  // per core: an instruction completed

    output reg  [3:0]  led
);
    // ------------------------------------------------------------ counters
    reg [31:0] commit_cnt [0:3];
    integer i;
    always @(posedge clk) begin
        if (!rst_n) begin
            for (i = 0; i < 4; i = i + 1) begin
                commit_cnt[i] <= 32'd0;
            end
        end else begin
            for (i = 0; i < 4; i = i + 1) begin
                if (commit_pulse[i])      commit_cnt[i] <= commit_cnt[i] + 32'd1;
            end
        end
    end

    // --------------------------------------------------------------- reads
    wire [5:0] word = req_addr[7:2];

    reg [31:0] rd_mux;
    always @(*) begin
        rd_mux = 32'd0;
        if      (word == 6'h00)      rd_mux = VERSION;
        else if (word == 6'h01)      rd_mux = NUM_CORES;
        else if (word == 6'h02)      rd_mux = sim_exit_code;
        else if (word[5:2] == 4'h1)  rd_mux = commit_cnt[word[1:0]];
        else if (word == 6'h20)      rd_mux = {28'd0, led};
        else if (P_CALIB_EN != 0 && word == 6'h21)
                                     rd_mux = {31'd0, calib_status};
    end

    // ------------------------------------------------- requests and writes
    reg        resp_pend_r;
    reg [31:0] rdata_r;
    assign req_rdy    = !resp_pend_r;
    assign resp_val   = resp_pend_r;
    assign resp_rdata = rdata_r;
    wire req_fire  = req_val && !resp_pend_r;
    wire resp_fire = resp_pend_r && resp_rdy;

    always @(posedge clk) begin
        if (!rst_n) begin
            resp_pend_r   <= 1'b0;
            rdata_r       <= 32'd0;
            sim_exit_val  <= 1'b0;
            sim_exit_code <= 32'd0;
            led           <= 4'd0;
        end else begin
            sim_exit_val <= 1'b0;
            if (req_fire) begin
                resp_pend_r <= 1'b1;
                rdata_r     <= rd_mux;
                if (req_we) begin
                    if (word == 6'h02) begin              // SIM_EXIT
                        if (req_wstrb[0]) sim_exit_code[7:0]   <= req_wdata[7:0];
                        if (req_wstrb[1]) sim_exit_code[15:8]  <= req_wdata[15:8];
                        if (req_wstrb[2]) sim_exit_code[23:16] <= req_wdata[23:16];
                        if (req_wstrb[3]) sim_exit_code[31:24] <= req_wdata[31:24];
                        sim_exit_val <= 1'b1;
                    end
                    if (word == 6'h20) begin              // GPIO_LED
                        if (req_wstrb[0]) led <= req_wdata[3:0];
                    end
                end
            end
            if (resp_fire) resp_pend_r <= 1'b0;
        end
    end
endmodule
