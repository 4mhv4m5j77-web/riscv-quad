`timescale 1 ns / 1 ps
// soc_top_mcore - the top level for the Arty A7-100T board: clocks, reset, pins and the chip.
//
// The core clock is 65 or 70 MHz, set by CORE_CLK_MHZ; the UART runs at 115200 baud. Vivado works
// out the core clock's timing constraint from the MMCM settings below.
//
// Two defines select the hardware. SYNTHESIS uses the FPGA's clock and buffer primitives; without
// it, simulation and lint get plain wires. SYNTH_MIG adds Xilinx's DDR3 controller and its pins,
// and needs P_DDR_REAL=1.
module soc_top_mcore #(
    parameter CORE_CLK_MHZ   = 70,
    parameter BOOT_INIT_FILE = "boot_lines.hex",
    // 1 = DDR3 memory; 0 = a small block RAM in its place
    parameter P_DDR_REAL     = 0,
    // 1 = 2 KiB UART receive FIFO; 0 = 16 bytes
    parameter P_UART_RX2K    = 0
) (
`ifdef SYNTH_MIG
    // DDR3 pins; the DDR3 controller brings its own constraints for them
    inout  wire [15:0] ddr3_dq,
    inout  wire [1:0]  ddr3_dqs_n,
    inout  wire [1:0]  ddr3_dqs_p,
    output wire [13:0] ddr3_addr,
    output wire [2:0]  ddr3_ba,
    output wire        ddr3_ras_n,
    output wire        ddr3_cas_n,
    output wire        ddr3_we_n,
    output wire        ddr3_reset_n,
    output wire [0:0]  ddr3_ck_p,
    output wire [0:0]  ddr3_ck_n,
    output wire [0:0]  ddr3_cke,
    output wire [0:0]  ddr3_cs_n,
    output wire [1:0]  ddr3_dm,
    output wire [0:0]  ddr3_odt,
`endif
    input  wire       CLK100MHZ,
    input  wire       ck_rst,          // high at rest, low when pressed
    input  wire       uart_txd_in,     // host -> FPGA (rx)
    output wire       uart_rxd_out,    // FPGA -> host (tx)
    output wire [3:0] led
);
    // ---------------------------------------------------------- frequency
    // The MMCM multiplies the 100 MHz board clock up to 700 or 650 MHz, then divides it by 10.
    localparam real MMCM_MULT = (CORE_CLK_MHZ == 70) ? 7.0
                              : (CORE_CLK_MHZ == 65) ? 6.5 : 0.0;
    localparam real MMCM_DIV0 = 10.0;
    localparam integer UART_DIV = (CORE_CLK_MHZ * 1000000) / 115200;
    initial begin
        if (MMCM_MULT == 0.0) begin
            $display("soc_top_mcore: unsupported CORE_CLK_MHZ %0d", CORE_CLK_MHZ);
            $finish;
        end
    end

    wire clk_core, mmcm_locked;
`ifdef SYNTHESIS
    wire clk_fb, clk0_out;
    MMCME2_BASE #(
        .CLKIN1_PERIOD   (10.0),
        .CLKFBOUT_MULT_F (MMCM_MULT),
        .DIVCLK_DIVIDE   (1),
        .CLKOUT0_DIVIDE_F(MMCM_DIV0)
    ) u_mmcm (
        .CLKIN1  (CLK100MHZ),
        .CLKFBIN (clk_fb),
        .CLKFBOUT(clk_fb),
        .CLKOUT0 (clk0_out),
        .CLKOUT0B(), .CLKOUT1(), .CLKOUT1B(), .CLKOUT2(), .CLKOUT2B(),
        .CLKOUT3(), .CLKOUT3B(), .CLKOUT4(), .CLKOUT5(), .CLKOUT6(),
        .CLKFBOUTB(),
        .LOCKED  (mmcm_locked),
        .PWRDWN  (1'b0),
        .RST     (1'b0)
    );
    BUFG u_bufg (.I(clk0_out), .O(clk_core));
`ifdef SYNTH_MIG
    // The DDR3 controller runs from the 100 MHz board clock and needs a 200 MHz reference, which
    // has its own PLL. Neither depends on CORE_CLK_MHZ.
    wire pll_clk_ref, mig_clk_ref, pll_fb;
    BUFG u_refbufg (.I(pll_clk_ref), .O(mig_clk_ref));
    PLLE2_BASE #(
        .CLKIN1_PERIOD (10.0),
        .CLKFBOUT_MULT (8),
        .DIVCLK_DIVIDE (1),
        .CLKOUT0_DIVIDE(4)
    ) u_refpll (
        .CLKIN1  (CLK100MHZ),
        .CLKFBIN (pll_fb),
        .CLKFBOUT(pll_fb),
        .CLKOUT0 (pll_clk_ref),
        .CLKOUT1(), .CLKOUT2(), .CLKOUT3(), .CLKOUT4(), .CLKOUT5(),
        .LOCKED  (),
        .PWRDWN  (1'b0),
        .RST     (1'b0)
    );
`endif
`else
    // Simulation and lint: the core runs on the board clock, and the lock comes a few cycles late.
    // CORE_CLK_MHZ then only sets the UART divisor.
    assign clk_core = CLK100MHZ;
    reg [3:0] lock_cnt_r = 4'd0;
    always @(posedge CLK100MHZ)
        if (!(&lock_cnt_r)) lock_cnt_r <= lock_cnt_r + 4'd1;
    assign mmcm_locked = &lock_cnt_r;
`endif

    // ------------------------------------------------------------------ reset
    // ck_rst is the reset button. Reset starts at once, when it is pressed or the MMCM loses lock,
    // and ends on a core clock edge, through two flip-flops.
    wire rst_async = !ck_rst || !mmcm_locked;
    (* ASYNC_REG = "TRUE" *) reg rst_sync0_r = 1'b1;
    (* ASYNC_REG = "TRUE" *) reg rst_sync1_r = 1'b1;
    always @(posedge clk_core or posedge rst_async) begin
        if (rst_async) begin
            rst_sync0_r <= 1'b1;
            rst_sync1_r <= 1'b1;
        end else begin
            rst_sync0_r <= 1'b0;
            rst_sync1_r <= rst_sync0_r;
        end
    end
    // The reset goes to thousands of registers. Ordinary wiring with that much fan-out is slow, so
    // it travels on a global buffer.
    wire rst;
`ifdef SYNTHESIS
    BUFG u_rstbufg (.I(rst_sync1_r), .O(rst));
`else
    assign rst = rst_sync1_r;
`endif

    // ------------------------------------------------------------------- SoC
    soc_mcore #(
        .P_UART_REAL   (1),
        .P_UART_CLK_DIV(UART_DIV),
        .BOOT_INIT_FILE(BOOT_INIT_FILE),
        .P_DDR_REAL    (P_DDR_REAL),
        .P_UART_RX2K   (P_UART_RX2K)
    ) u_soc (
`ifdef SYNTH_MIG
        .ddr3_dq(ddr3_dq), .ddr3_dqs_n(ddr3_dqs_n), .ddr3_dqs_p(ddr3_dqs_p),
        .ddr3_addr(ddr3_addr), .ddr3_ba(ddr3_ba), .ddr3_ras_n(ddr3_ras_n),
        .ddr3_cas_n(ddr3_cas_n), .ddr3_we_n(ddr3_we_n),
        .ddr3_reset_n(ddr3_reset_n), .ddr3_ck_p(ddr3_ck_p),
        .ddr3_ck_n(ddr3_ck_n), .ddr3_cke(ddr3_cke), .ddr3_cs_n(ddr3_cs_n),
        .ddr3_dm(ddr3_dm), .ddr3_odt(ddr3_odt),
        .mig_sys_clk(CLK100MHZ), .mig_clk_ref(mig_clk_ref),
`endif
        .clk(clk_core), .rst(rst),
        .uart_rx(uart_txd_in), .uart_tx(uart_rxd_out), .led(led),
        .ui_clk_ext(1'b0),      // simulation only
        .sim_exit_val(), .sim_exit_code(),
        .commit_val(), .commit_pc(), .commit_inst(), .commit_wen(),
        .commit_waddr(), .commit_wdata(),
        .svc_val(), .svc_hart(), .svc_op(), .svc_addr(), .svc_data(),
        .svc_sc_success(),
        .psvc_val(), .psvc_hart(), .psvc_we(), .psvc_addr(), .psvc_data()
    );
endmodule
