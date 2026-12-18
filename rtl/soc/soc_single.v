`timescale 1 ns / 1 ps
// soc_single - a one-core version of the chip, for simulation only. One core is simpler to compare
// with the reference model.
//
// It has one core, an I-cache, an undivided D-cache, no rings and no interrupts. The memory, the
// other peripherals and the parameters are as in soc_mcore.v, which explains them.
module soc_single #(
    parameter [31:0] HART_ID     = 32'd0,
    parameter        DDR_LINES   = 16384,       // size of the DDR3 stand-in, in 16-byte lines
    parameter        P_CACHE_CAP = 4096,        // bytes in each cache
    parameter        P_UART_REAL = 0,           // 1 = include the UART
    parameter        P_UART_CLK_DIV = 868,      // clock cycles per UART bit
    parameter        P_UART_RX2K = 0,           // 1 = 2 KiB receive FIFO; 0 = 16 bytes

    parameter        BOOT_INIT_FILE = "",       // boot RAM contents
    parameter        P_DDR_REAL    = 0,         // 1 = ddr3_bridge and ddr3_mem
    // for the simulation model in ddr3_mem.v
    parameter        P_STUB_LINES  = 2097152,   // size in 16-byte lines (32 MiB)
    parameter        P_STUB_LAT_UI = 48,
    parameter        P_CAL_MODE    = 0,
    parameter        P_CAL_DELAY   = 0,
    parameter        P_UI_CLK_EXT  = 0          // 1 = clocked by ui_clk_ext
) (
    input  wire         clk,
    input  wire         rst,

    // UART and LEDs; without a UART, uart_tx stays high
    input  wire         uart_rx,
    output wire         uart_tx,
    output wire [3:0]   led,

    // clock for the DDR3 simulation model, if P_UI_CLK_EXT=1
    input  wire         ui_clk_ext,

    // soc_ctrl's SIM_EXIT register
    output wire         sim_exit_val,
    output wire [31:0]  sim_exit_code,

    // for the tests: each instruction the core completes
    output wire         commit_val,
    output wire [31:0]  commit_pc,
    output wire [31:0]  commit_inst,
    output wire         commit_wen,
    output wire [4:0]   commit_waddr,
    output wire [31:0]  commit_wdata,

    // for the tests: each operation the D-cache performs
    output wire         svc_val,
    output wire [1:0]   svc_hart,
    output wire [5:0]   svc_op,
    output wire [31:0]  svc_addr,
    output wire [31:0]  svc_data,
    output wire         svc_sc_success
);
    localparam [5:0] OP_READ = 6'h00, OP_WRITE = 6'h01;

    // ------------------------------------------------------------------ core
    wire        imem_req_val, imem_req_rdy, imem_resp_val, imem_resp_rdy;
    wire [31:0] imem_req_addr, imem_resp_data;
    wire        dmem_req_val, dmem_req_rdy, dmem_resp_val, dmem_resp_rdy;
    wire        dmem_req_periph;
    wire [5:0]  dmem_req_op;
    wire [31:0] dmem_req_addr, dmem_req_wdata, dmem_resp_data;
    wire [3:0]  dmem_req_wstrb;
    wire        dmem_resp_sc_fail;

    core #(.HART_ID(HART_ID)) u_core (
        .timer_irq(1'b0), .soft_irq(1'b0), .ext_irq(1'b0),
        .clk(clk), .rst(rst),
        .imem_req_val(imem_req_val), .imem_req_rdy(imem_req_rdy),
        .imem_req_addr(imem_req_addr),
        .imem_resp_val(imem_resp_val), .imem_resp_rdy(imem_resp_rdy),
        .imem_resp_data(imem_resp_data),
        .dmem_req_val(dmem_req_val), .dmem_req_rdy(dmem_req_rdy),
        .dmem_req_op(dmem_req_op), .dmem_req_addr(dmem_req_addr),
        .dmem_req_periph(dmem_req_periph),
        .dmem_req_wdata(dmem_req_wdata), .dmem_req_wstrb(dmem_req_wstrb),
        .dmem_resp_val(dmem_resp_val), .dmem_resp_rdy(dmem_resp_rdy),
        .dmem_resp_data(dmem_resp_data), .dmem_resp_sc_fail(dmem_resp_sc_fail),
        .commit_val(commit_val), .commit_pc(commit_pc),
        .commit_inst(commit_inst), .commit_wen(commit_wen),
        .commit_waddr(commit_waddr), .commit_wdata(commit_wdata)
    );

    // --------------------------------------------------------------- I-cache
    wire        ic_mem_req_val, ic_mem_req_rdy, ic_mem_resp_val, ic_mem_resp_rdy;
    wire        ic_mem_req_we;
    wire [31:4] ic_mem_req_addr;
    wire [127:0] ic_mem_req_wline, ic_mem_resp_rline;

    cache #(.P_CAPACITY(P_CACHE_CAP), .P_ASSOC(2), .P_NUM_BANKS(0)) u_icache (
        .clk(clk), .rst(rst),
        .req_val(imem_req_val), .req_rdy(imem_req_rdy),
        .req_op(OP_READ), .req_addr(imem_req_addr),
        .req_wdata(32'd0), .req_wstrb(4'd0), .req_hart(2'd0),
        .resp_val(imem_resp_val), .resp_rdy(imem_resp_rdy),
        .resp_rdata(imem_resp_data), .resp_sc_fail(),
        .mem_req_val(ic_mem_req_val), .mem_req_rdy(ic_mem_req_rdy),
        .mem_req_we(ic_mem_req_we), .mem_req_addr(ic_mem_req_addr),
        .mem_req_wline(ic_mem_req_wline),
        .mem_resp_val(ic_mem_resp_val), .mem_resp_rdy(ic_mem_resp_rdy),
        .mem_resp_rline(ic_mem_resp_rline),
        .svc_val(), .svc_hart(), .svc_op(), .svc_addr(), .svc_data(),
        .svc_sc_success()
    );

    // -------------------------------------------- splitter, D-cache, peripherals
    wire        dc_req_val, dc_req_rdy, dc_resp_val, dc_resp_rdy;
    wire [5:0]  dc_req_op;
    wire [31:0] dc_req_addr, dc_req_wdata, dc_resp_rdata;
    wire [3:0]  dc_req_wstrb;
    wire        pp_req_val, pp_req_rdy, pp_resp_val, pp_resp_rdy;
    wire        pp_req_we;
    wire [11:0] pp_req_addr;
    wire [31:0] pp_req_wdata, pp_resp_rdata;
    wire [3:0]  pp_req_wstrb;
    wire        dc_resp_sc_fail;

    dmem_splitter u_split (
        .core_req_val(dmem_req_val), .core_req_rdy(dmem_req_rdy),
        .core_req_we(dmem_req_op == OP_WRITE),
        .core_req_op(dmem_req_op), .core_req_addr(dmem_req_addr),
        .core_req_periph(dmem_req_periph),
        .core_req_wdata(dmem_req_wdata), .core_req_wstrb(dmem_req_wstrb),
        .core_resp_val(dmem_resp_val), .core_resp_rdy(dmem_resp_rdy),
        .core_resp_rdata(dmem_resp_data),
        .cache_req_val(dc_req_val), .cache_req_rdy(dc_req_rdy),
        .cache_req_we(),   // the cache reads op instead
        .cache_req_op(dc_req_op), .cache_req_addr(dc_req_addr),
        .cache_req_wdata(dc_req_wdata), .cache_req_wstrb(dc_req_wstrb),
        .cache_resp_val(dc_resp_val), .cache_resp_rdy(dc_resp_rdy),
        .cache_resp_rdata(dc_resp_rdata),
        .periph_req_val(pp_req_val), .periph_req_rdy(pp_req_rdy),
        .periph_req_we(pp_req_we), .periph_req_addr(pp_req_addr),
        .periph_req_wdata(pp_req_wdata), .periph_req_wstrb(pp_req_wstrb),
        .periph_resp_val(pp_resp_val), .periph_resp_rdy(pp_resp_rdy),
        .periph_resp_rdata(pp_resp_rdata)
    );
    // not through the splitter: only the cache produces it
    assign dmem_resp_sc_fail = dc_resp_sc_fail;

    wire        dcm_req_val, dcm_req_rdy, dcm_resp_val, dcm_resp_rdy;
    wire        dcm_req_we;
    wire [31:4] dcm_req_addr;
    wire [127:0] dcm_req_wline, dcm_resp_rline;

    cache #(.P_CAPACITY(P_CACHE_CAP), .P_ASSOC(2), .P_NUM_BANKS(0)) u_dcache (
        .clk(clk), .rst(rst),
        .req_val(dc_req_val), .req_rdy(dc_req_rdy),
        .req_op(dc_req_op), .req_addr(dc_req_addr),
        .req_wdata(dc_req_wdata), .req_wstrb(dc_req_wstrb),
        .req_hart(HART_ID[1:0]),
        .resp_val(dc_resp_val), .resp_rdy(dc_resp_rdy),
        .resp_rdata(dc_resp_rdata), .resp_sc_fail(dc_resp_sc_fail),
        .mem_req_val(dcm_req_val), .mem_req_rdy(dcm_req_rdy),
        .mem_req_we(dcm_req_we), .mem_req_addr(dcm_req_addr),
        .mem_req_wline(dcm_req_wline),
        .mem_resp_val(dcm_resp_val), .mem_resp_rdy(dcm_resp_rdy),
        .mem_resp_rline(dcm_resp_rline),
        .svc_val(svc_val), .svc_hart(svc_hart), .svc_op(svc_op),
        .svc_addr(svc_addr), .svc_data(svc_data),
        .svc_sc_success(svc_sc_success)
    );

    // Peripherals: soc_ctrl at 0x100-0x1FF and, with P_UART_REAL=1, the UART at 0x000-0x00F. Any
    // other address reads 0 and ignores writes (LEG_SHIM). The choice is registered when a request
    // is accepted, because the address may change before the response.
    localparam [1:0] LEG_SHIM = 2'd0, LEG_CTRL = 2'd1, LEG_UART = 2'd2;
    wire        ctrl_sel = (pp_req_addr[11:8] == 4'h1);
    wire        uart_sel = (P_UART_REAL != 0) && (pp_req_addr[11:4] == 8'h00);
    wire [1:0]  leg_sel  = ctrl_sel ? LEG_CTRL
                         : uart_sel ? LEG_UART : LEG_SHIM;
    wire        ctrl_req_val, ctrl_req_rdy, ctrl_resp_val, ctrl_resp_rdy;
    wire [31:0] ctrl_resp_rdata;
    wire        ua_req_val, ua_req_rdy, ua_resp_val, ua_resp_rdy;
    wire [31:0] ua_resp_rdata;
    reg         route_pend_r;         // a request is in progress
    reg  [1:0]  route_leg_r;          // where it went
    wire        shim_resp_val = route_pend_r && (route_leg_r == LEG_SHIM);

    assign ctrl_req_val = pp_req_val && (leg_sel == LEG_CTRL) && !route_pend_r;
    assign ua_req_val   = pp_req_val && (leg_sel == LEG_UART) && !route_pend_r;
    assign pp_req_rdy   = !route_pend_r &&
                          (leg_sel == LEG_CTRL ? ctrl_req_rdy
                         : leg_sel == LEG_UART ? ua_req_rdy : 1'b1);
    assign pp_resp_val  = (route_leg_r == LEG_CTRL) ? ctrl_resp_val
                        : (route_leg_r == LEG_UART) ? ua_resp_val
                        : shim_resp_val;
    assign pp_resp_rdata = (route_leg_r == LEG_CTRL) ? ctrl_resp_rdata
                         : (route_leg_r == LEG_UART) ? ua_resp_rdata
                         : 32'd0;
    assign ctrl_resp_rdy = route_pend_r && (route_leg_r == LEG_CTRL) && pp_resp_rdy;
    assign ua_resp_rdy   = route_pend_r && (route_leg_r == LEG_UART) && pp_resp_rdy;

    always @(posedge clk) begin
        if (rst) begin
            route_pend_r <= 1'b0;
            route_leg_r  <= LEG_SHIM;
        end else if (!route_pend_r) begin
            if (pp_req_val && pp_req_rdy) begin
                route_pend_r <= 1'b1;
                route_leg_r  <= leg_sel;
            end
        end else if (pp_resp_val && pp_resp_rdy) begin
            route_pend_r <= 1'b0;
        end
    end

    // ------------------------------------------------------------------ UART
    generate if (P_UART_REAL != 0) begin : g_uart
        wire        u_sel, u_ready;
        wire [3:0]  u_wstrb, u_addr;
        wire [31:0] u_wdata, u_rdata;
        uart_adapter u_uadapt (
            .clk(clk), .rst(rst),
            .req_val(ua_req_val), .req_rdy(ua_req_rdy),
            .req_we(pp_req_we), .req_addr(pp_req_addr[3:0]),
            .req_wdata(pp_req_wdata), .req_wstrb(pp_req_wstrb),
            .resp_val(ua_resp_val), .resp_rdy(ua_resp_rdy),
            .resp_rdata(ua_resp_rdata),
            .sel(u_sel), .ready(u_ready), .wstrb(u_wstrb), .addr(u_addr),
            .wdata(u_wdata), .rdata(u_rdata)
        );
        uart #(.CLK_DIV(P_UART_CLK_DIV), .RX_2K(P_UART_RX2K)) u_uart (
            .clk(clk), .rst_n(!rst),
            .sel(u_sel), .ready(u_ready), .wstrb(u_wstrb), .addr(u_addr),
            .wdata(u_wdata), .rdata(u_rdata),
            .tx(uart_tx), .rx(uart_rx), .irq()
        );
    end else begin : g_nouart
        assign ua_req_rdy    = 1'b1;   // never used: uart_sel is 0
        assign ua_resp_val   = 1'b0;
        assign ua_resp_rdata = 32'd0;
        assign uart_tx       = 1'b1;   // line idle
    end endgenerate

    // With DDR3, LED 1 shows that the memory is ready instead of its GPIO bit.
    wire       calib_ok;
    wire [3:0] led_gpio;
    assign led = (P_DDR_REAL != 0)
               ? {led_gpio[3:2], calib_ok, led_gpio[0]}
               : led_gpio;

    soc_ctrl #(.VERSION(32'h0000_0004), .NUM_CORES(32'd1),
               .P_CALIB_EN(P_DDR_REAL)) u_ctrl (
        .clk(clk), .rst_n(!rst),
        .calib_status(calib_ok && (P_DDR_REAL != 0)),
        .req_val(ctrl_req_val), .req_rdy(ctrl_req_rdy),
        .req_we(pp_req_we), .req_addr(pp_req_addr[7:0]),
        .req_wdata(pp_req_wdata), .req_wstrb(pp_req_wstrb),
        .resp_val(ctrl_resp_val), .resp_rdy(ctrl_resp_rdy),
        .resp_rdata(ctrl_resp_rdata),
        .sim_exit_val(sim_exit_val), .sim_exit_code(sim_exit_code),
        .commit_pulse({3'b000, commit_val}),
        .led(led_gpio)
    );

    // ---------------------------------------------------------------- memory
    wire        boot_req_val, boot_req_rdy, boot_resp_val, boot_resp_rdy;
    wire        boot_req_we;
    wire [31:4] boot_req_addr;
    wire [127:0] boot_req_wline, boot_resp_rline;
    wire        dw_req_val, dw_req_rdy, dw_resp_val, dw_resp_rdy;
    wire        dw_req_we;
    wire [31:4] dw_req_addr;
    wire [127:0] dw_req_wline, dw_resp_rline;

    mem_arbiter2 u_marb (
        .clk(clk), .rst(rst),
        .calib_ok(calib_ok),
        .req0_val(ic_mem_req_val), .req0_rdy(ic_mem_req_rdy),
        .req0_we(ic_mem_req_we), .req0_addr(ic_mem_req_addr),
        .req0_wline(ic_mem_req_wline),
        .resp0_val(ic_mem_resp_val), .resp0_rdy(ic_mem_resp_rdy),
        .resp0_rline(ic_mem_resp_rline),
        .req1_val(dcm_req_val), .req1_rdy(dcm_req_rdy),
        .req1_we(dcm_req_we), .req1_addr(dcm_req_addr),
        .req1_wline(dcm_req_wline),
        .resp1_val(dcm_resp_val), .resp1_rdy(dcm_resp_rdy),
        .resp1_rline(dcm_resp_rline),
        .boot_req_val(boot_req_val), .boot_req_rdy(boot_req_rdy),
        .boot_req_we(boot_req_we), .boot_req_addr(boot_req_addr),
        .boot_req_wline(boot_req_wline),
        .boot_resp_val(boot_resp_val), .boot_resp_rdy(boot_resp_rdy),
        .boot_resp_rline(boot_resp_rline),
        .ddr3_req_val(dw_req_val), .ddr3_req_rdy(dw_req_rdy),
        .ddr3_req_we(dw_req_we), .ddr3_req_addr(dw_req_addr),
        .ddr3_req_wline(dw_req_wline),
        .ddr3_resp_val(dw_resp_val), .ddr3_resp_rdy(dw_resp_rdy),
        .ddr3_resp_rline(dw_resp_rline)
    );

    bram_line #(.LINES(1024), .INIT_FILE(BOOT_INIT_FILE)) u_bootram ( // 16 KiB
        .clk(clk), .rst(rst),
        .req_val(boot_req_val), .req_rdy(boot_req_rdy),
        .req_we(boot_req_we), .req_line(boot_req_addr[13:4]),
        .req_wline(boot_req_wline),
        .resp_val(boot_resp_val), .resp_rdy(boot_resp_rdy),
        .resp_rline(boot_resp_rline)
    );

    generate if (P_DDR_REAL == 0) begin : g_ddrwin
        // a block RAM in place of DDR3; tests load it directly
        assign calib_ok = 1'b1;
        bram_line #(.LINES(DDR_LINES)) u_ddrwin (
            .clk(clk), .rst(rst),
            .req_val(dw_req_val), .req_rdy(dw_req_rdy),
            .req_we(dw_req_we),
            .req_line(dw_req_addr[4 +: $clog2(DDR_LINES)]),
            .req_wline(dw_req_wline),
            .resp_val(dw_resp_val), .resp_rdy(dw_resp_rdy),
            .resp_rline(dw_resp_rline)
        );
        wire _unused_ddrwin = &{1'b0, ui_clk_ext, 1'b0};
    end else begin : g_ddrreal
        wire         ui_clk, ui_rdy, cal_done_ui;
        wire         mp_valid, mp_we, mp_ready, mp_rvalid, mp_rrdy;
        wire [27:4]  mp_line;
        wire [127:0] mp_wline, mp_rline;
        wire [15:0]  mp_wen;

        // The bridge's FIFOs cross between clk and the memory's ui_clk. Both ends reset as soon as
        // either side is not ready. Each end leaves reset on its own clock, after it has seen the
        // other side ready.
        wire either_nrdy = rst || !ui_rdy;
        (* ASYNC_REG = "TRUE" *) reg [1:0] ui_rdy_sync_c_r;
        always @(posedge clk or posedge rst) begin
            if (rst) ui_rdy_sync_c_r <= 2'b00;
            else     ui_rdy_sync_c_r <= {ui_rdy_sync_c_r[0], ui_rdy};
        end
        (* ASYNC_REG = "TRUE" *) reg [1:0] core_rdy_sync_u_r;
        always @(posedge ui_clk or negedge ui_rdy) begin
            if (!ui_rdy) core_rdy_sync_u_r <= 2'b00;
            else         core_rdy_sync_u_r <= {core_rdy_sync_u_r[0], !rst};
        end
        reg fifo_rst_c_n_r;
        always @(posedge clk or posedge either_nrdy) begin
            if (either_nrdy) fifo_rst_c_n_r <= 1'b0;
            else             fifo_rst_c_n_r <= ui_rdy_sync_c_r[1];
        end
        reg fifo_rst_u_n_r;
        always @(posedge ui_clk or posedge either_nrdy) begin
            if (either_nrdy) fifo_rst_u_n_r <= 1'b0;
            else             fifo_rst_u_n_r <= core_rdy_sync_u_r[1];
        end

        // calib_done is in the ui_clk domain and, once high, stays high until reset
        (* ASYNC_REG = "TRUE" *) reg [1:0] calib_sync_r;
        always @(posedge clk or posedge rst) begin
            if (rst) calib_sync_r <= 2'b00;
            else     calib_sync_r <= {calib_sync_r[0], cal_done_ui};
        end
        assign calib_ok = calib_sync_r[1];

        ddr3_bridge u_bridge (
            .clk(clk), .rst(rst), .fifo_rst_c_n(fifo_rst_c_n_r),
            .req_val(dw_req_val), .req_rdy(dw_req_rdy),
            .req_we(dw_req_we), .req_addr(dw_req_addr),
            .req_wline(dw_req_wline),
            .resp_val(dw_resp_val), .resp_rdy(dw_resp_rdy),
            .resp_rline(dw_resp_rline),
            .ui_clk(ui_clk), .fifo_rst_u_n(fifo_rst_u_n_r),
            .mp_valid(mp_valid), .mp_we(mp_we), .mp_line(mp_line),
            .mp_wline(mp_wline), .mp_wen(mp_wen), .mp_ready(mp_ready),
            .mp_rvalid(mp_rvalid), .mp_rline(mp_rline), .mp_rrdy(mp_rrdy)
        );

        ddr3_mem #(
            .STUB_LINES(P_STUB_LINES), .STUB_LAT_UI(P_STUB_LAT_UI),
            .CAL_MODE(P_CAL_MODE), .CAL_DELAY(P_CAL_DELAY),
            .UI_CLK_EXT(P_UI_CLK_EXT)
        ) u_ddr3 (
            .mig_sys_clk(1'b0), .mig_clk_ref(1'b0),
            .clk_in(clk), .rst_in_n(!rst), .ui_clk_ext(ui_clk_ext),
            .ui_clk(ui_clk), .ui_rst_n(ui_rdy), .calib_done(cal_done_ui),
            .mp_valid(mp_valid), .mp_we(mp_we), .mp_line(mp_line),
            .mp_wline(mp_wline), .mp_wen(mp_wen), .mp_ready(mp_ready),
            .mp_rvalid(mp_rvalid), .mp_rline(mp_rline), .mp_rrdy(mp_rrdy)
        );
    end endgenerate
endmodule
