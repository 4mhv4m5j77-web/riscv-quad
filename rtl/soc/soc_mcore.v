`timescale 1 ns / 1 ps
// soc_mcore - the chip: four RISC-V cores that share a data cache, memory and peripherals.
//
//   cores        Four, each with its own I-cache. A dmem_splitter sends a core's data requests to
//                the D-cache or to the peripherals.
//   D-cache      Four banks, joined to the cores by cachenet. Address bits [5:4] choose the bank.
//   memory       Two memnets carry cache lines, one for the I-caches and one for the D-cache
//                banks. mem_arbiter2 merges them and picks the boot RAM or DDR3.
//   peripherals  periph_arbiter4 merges the cores' requests for the UART, soc_ctrl, the timers and
//                the software interrupts.
//
// Core i is hart i. It, its I-cache and D-cache bank i are at node i of their rings.
//
//   0x0000_0000   16 KiB   boot RAM
//   0x4000_0000  256 MiB   DDR3
//   0xF000_0000   16 B     UART
//   0xF000_0100  256 B     soc_ctrl
//   0xF000_0200  256 B     mtimer: a timer interrupt for each core
//   0xF000_0300  256 B     msip: lets one core interrupt another
//
// By default there is no UART, and a 256 KiB block RAM stands in for DDR3, for quick simulation.
// The board has both (soc_top_mcore.v).
module soc_mcore #(
    parameter        DDR_LINES   = 16384,       // size of the DDR3 stand-in, in 16-byte lines;
                                                // addresses wrap beyond it
    parameter        P_CACHE_CAP = 4096,        // bytes in each I-cache and D-cache bank
    parameter        BOOT_INIT_FILE = "",       // boot RAM contents; "" = the test loads it
    parameter        P_UART_REAL = 0,           // 1 = include the UART
    parameter        P_UART_CLK_DIV = 868,      // clock cycles per UART bit
    parameter        P_UART_RX2K = 0,           // 1 = 2 KiB receive FIFO; 0 = 16 bytes
    parameter        P_DDR_REAL    = 0,         // 1 = ddr3_bridge and ddr3_mem
    // for the simulation model in ddr3_mem.v
    parameter        P_STUB_LINES  = 2097152,   // size in 16-byte lines (32 MiB)
    parameter        P_STUB_LAT_UI = 48,        // ui_clk cycles per access
    parameter        P_CAL_MODE    = 0,         // ready: 0 = at once, 1 = delayed, 2 = never
    parameter        P_CAL_DELAY   = 0,         // that delay, in ui_clk cycles
    parameter        P_UI_CLK_EXT  = 0          // 1 = clocked by ui_clk_ext
) (
`ifdef SYNTH_MIG
    // DDR3 pins and clocks, for the board
    inout  wire [15:0]  ddr3_dq,
    inout  wire [1:0]   ddr3_dqs_n,
    inout  wire [1:0]   ddr3_dqs_p,
    output wire [13:0]  ddr3_addr,
    output wire [2:0]   ddr3_ba,
    output wire         ddr3_ras_n,
    output wire         ddr3_cas_n,
    output wire         ddr3_we_n,
    output wire         ddr3_reset_n,
    output wire [0:0]   ddr3_ck_p,
    output wire [0:0]   ddr3_ck_n,
    output wire [0:0]   ddr3_cke,
    output wire [0:0]   ddr3_cs_n,
    output wire [1:0]   ddr3_dm,
    output wire [0:0]   ddr3_odt,
    input  wire         mig_sys_clk,
    input  wire         mig_clk_ref,
`endif
`ifdef RING_DELAY_INJECT
    // Simulation only: random delays, to test that nothing depends on how long memory and the
    // rings take. inj_seed starts the random sequence; 0 means no delays. Delays apply to memory
    // requests, memory responses and responses leaving the rings. A delay hides valid from the
    // receiver and ready from the sender for a cycle, so the transfer happens later, unchanged.
    input  wire [31:0]  inj_seed,
    // cycles in which a delay held a response back, on cachenet and on the I-cache and D-cache
    // memnets
    output reg  [31:0]  inj_ejstall_cn,
    output reg  [31:0]  inj_ejstall_mi,
    output reg  [31:0]  inj_ejstall_md,
`endif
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

    // The ports from here on are for the simulation tests; the board leaves them open.

    // each instruction a core completes: hart h uses bit h, or slice [h*W +: W]
    output wire [3:0]   commit_val,
    output wire [127:0] commit_pc,      // 4 x [31:0]
    output wire [127:0] commit_inst,    // 4 x [31:0]
    output wire [3:0]   commit_wen,
    output wire [19:0]  commit_waddr,   // 4 x [4:0]
    output wire [127:0] commit_wdata,   // 4 x [31:0]

    // each operation a D-cache bank performs, in order: bank b uses bit b, or slice [b*W +: W]
    output wire [3:0]   svc_val,
    output wire [7:0]   svc_hart,       // 4 x [1:0]
    output wire [23:0]  svc_op,         // 4 x [5:0]
    output wire [127:0] svc_addr,       // 4 x [31:0]
    output wire [127:0] svc_data,       // 4 x [31:0]
    output wire [3:0]   svc_sc_success,

    // each peripheral request, in order
    output wire         psvc_val,
    output wire [1:0]   psvc_hart,
    output wire         psvc_we,
    output wire [11:0]  psvc_addr,
    output wire [31:0]  psvc_data
);
    localparam [5:0] OP_READ = 6'h00, OP_WRITE = 6'h01;

    // --------------------------------------------------- wires between the blocks
    // cachenet, core side
    wire [3:0]   cn_core_req_val, cn_core_req_rdy;
    wire [23:0]  cn_core_req_op;
    wire [127:0] cn_core_req_addr, cn_core_req_wdata;
    wire [15:0]  cn_core_req_wstrb;
    wire [7:0]   cn_core_req_hart;
    wire [3:0]   cn_core_resp_val, cn_core_resp_rdy;
    wire [127:0] cn_core_resp_rdata;
    wire [3:0]   cn_core_resp_scfail;

    // cachenet, bank side
    wire [3:0]   cn_bank_req_val, cn_bank_req_rdy;
    wire [23:0]  cn_bank_req_op;
    wire [127:0] cn_bank_req_addr, cn_bank_req_wdata;
    wire [15:0]  cn_bank_req_wstrb;
    wire [7:0]   cn_bank_req_hart;
    wire [3:0]   cn_bank_resp_val, cn_bank_resp_rdy;
    wire [127:0] cn_bank_resp_rdata;
    wire [3:0]   cn_bank_resp_scfail;

    // D-cache memnet
    wire [3:0]   dmemnet_up_req_val, dmemnet_up_req_rdy, dmemnet_up_req_we;
    wire [111:0] dmemnet_up_req_addr;     // 4 x [31:4]
    wire [511:0] dmemnet_up_req_wline;    // 4 x [127:0]
    wire [3:0]   dmemnet_up_resp_val, dmemnet_up_resp_rdy;
    wire [511:0] dmemnet_up_resp_rline;

    // I-cache memnet
    wire [3:0]   imemnet_up_req_val, imemnet_up_req_rdy, imemnet_up_req_we;
    wire [111:0] imemnet_up_req_addr;
    wire [511:0] imemnet_up_req_wline;
    wire [3:0]   imemnet_up_resp_val, imemnet_up_resp_rdy;
    wire [511:0] imemnet_up_resp_rline;

    // Responses leave the rings through these masks. In simulation a thr_* bit can hold one back
    // for a cycle; without RING_DELAY_INJECT they are all 0.
    wire [3:0]   thr_cnr, thr_mir, thr_mdr;        // one bit per port
    wire [3:0]   split_cresp_val, split_cresp_rdy; // cachenet to the splitters
    wire [3:0]   ic_mresp_val,    ic_mresp_rdy;    // I-cache memnet to the I-caches
    wire [3:0]   db_mresp_val,    db_mresp_rdy;    // D-cache memnet to the banks
    assign split_cresp_val     = cn_core_resp_val    & ~thr_cnr;
    assign cn_core_resp_rdy    = split_cresp_rdy     & ~thr_cnr;
    assign ic_mresp_val        = imemnet_up_resp_val & ~thr_mir;
    assign imemnet_up_resp_rdy = ic_mresp_rdy        & ~thr_mir;
    assign db_mresp_val        = dmemnet_up_resp_val & ~thr_mdr;
    assign dmemnet_up_resp_rdy = db_mresp_rdy        & ~thr_mdr;

    // each core's peripheral requests
    wire [3:0]   pp_req_val, pp_req_rdy, pp_req_we;
    wire [47:0]  pp_req_addr;             // 4 x [11:0]
    wire [127:0] pp_req_wdata;            // 4 x [31:0]
    wire [15:0]  pp_req_wstrb;            // 4 x [3:0]
    wire [3:0]   pp_resp_val, pp_resp_rdy;
    wire [127:0] pp_resp_rdata;           // 4 x [31:0]

    // interrupt requests, one bit per core; the UART's goes to all four
    wire [3:0] timer_irq;
    wire [3:0] soft_irq;
    wire       ext_irq;

    // --------------------------------------------- cores, I-caches and splitters
    // sc_fail, the result of a store-conditional, goes from cachenet straight to the core. The
    // splitter does not carry it, because the core never sends an atomic to a peripheral.
    genvar c;
    generate for (c = 0; c < 4; c = c + 1) begin : g_core
        localparam [31:0] LHART = c;

        wire        imem_req_val, imem_req_rdy, imem_resp_val, imem_resp_rdy;
        wire [31:0] imem_req_addr, imem_resp_data;
        wire        dmem_req_val, dmem_req_rdy, dmem_resp_val, dmem_resp_rdy;
        wire        dmem_req_periph;
        wire [5:0]  dmem_req_op;
        wire [31:0] dmem_req_addr, dmem_req_wdata, dmem_resp_data;
        wire [3:0]  dmem_req_wstrb;

        core #(.HART_ID(LHART)) u_core (
            .timer_irq(timer_irq[c]),
            .soft_irq(soft_irq[c]), .ext_irq(ext_irq),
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
            .dmem_resp_data(dmem_resp_data),
            .dmem_resp_sc_fail(cn_core_resp_scfail[c]),
            .commit_val(commit_val[c]), .commit_pc(commit_pc[c*32 +: 32]),
            .commit_inst(commit_inst[c*32 +: 32]), .commit_wen(commit_wen[c]),
            .commit_waddr(commit_waddr[c*5 +: 5]),
            .commit_wdata(commit_wdata[c*32 +: 32])
        );

        // I-cache
        cache #(.P_CAPACITY(P_CACHE_CAP), .P_ASSOC(2), .P_NUM_BANKS(0)) u_icache (
            .clk(clk), .rst(rst),
            .req_val(imem_req_val), .req_rdy(imem_req_rdy),
            .req_op(OP_READ), .req_addr(imem_req_addr),
            .req_wdata(32'd0), .req_wstrb(4'd0), .req_hart(LHART[1:0]),
            .resp_val(imem_resp_val), .resp_rdy(imem_resp_rdy),
            .resp_rdata(imem_resp_data), .resp_sc_fail(),
            .mem_req_val(imemnet_up_req_val[c]), .mem_req_rdy(imemnet_up_req_rdy[c]),
            .mem_req_we(imemnet_up_req_we[c]),
            .mem_req_addr(imemnet_up_req_addr[c*28 +: 28]),
            .mem_req_wline(imemnet_up_req_wline[c*128 +: 128]),
            .mem_resp_val(ic_mresp_val[c]),
            .mem_resp_rdy(ic_mresp_rdy[c]),
            .mem_resp_rline(imemnet_up_resp_rline[c*128 +: 128]),
            .svc_val(), .svc_hart(), .svc_op(), .svc_addr(), .svc_data(),
            .svc_sc_success()
        );

        dmem_splitter u_split (
            .core_req_val(dmem_req_val), .core_req_rdy(dmem_req_rdy),
            .core_req_we(dmem_req_op == OP_WRITE),
            .core_req_op(dmem_req_op), .core_req_addr(dmem_req_addr),
            .core_req_periph(dmem_req_periph),
            .core_req_wdata(dmem_req_wdata), .core_req_wstrb(dmem_req_wstrb),
            .core_resp_val(dmem_resp_val), .core_resp_rdy(dmem_resp_rdy),
            .core_resp_rdata(dmem_resp_data),
            .cache_req_val(cn_core_req_val[c]), .cache_req_rdy(cn_core_req_rdy[c]),
            .cache_req_we(),   // the cache reads op instead
            .cache_req_op(cn_core_req_op[c*6 +: 6]),
            .cache_req_addr(cn_core_req_addr[c*32 +: 32]),
            .cache_req_wdata(cn_core_req_wdata[c*32 +: 32]),
            .cache_req_wstrb(cn_core_req_wstrb[c*4 +: 4]),
            .cache_resp_val(split_cresp_val[c]),
            .cache_resp_rdy(split_cresp_rdy[c]),
            .cache_resp_rdata(cn_core_resp_rdata[c*32 +: 32]),
            .periph_req_val(pp_req_val[c]), .periph_req_rdy(pp_req_rdy[c]),
            .periph_req_we(pp_req_we[c]), .periph_req_addr(pp_req_addr[c*12 +: 12]),
            .periph_req_wdata(pp_req_wdata[c*32 +: 32]),
            .periph_req_wstrb(pp_req_wstrb[c*4 +: 4]),
            .periph_resp_val(pp_resp_val[c]), .periph_resp_rdy(pp_resp_rdy[c]),
            .periph_resp_rdata(pp_resp_rdata[c*32 +: 32])
        );
        // the hart number is also the node that the responses go back to
        assign cn_core_req_hart[c*2 +: 2] = LHART[1:0];
    end endgenerate

    // ------------------------------------------------------------- cachenet
    cachenet u_cachenet (
        .clk(clk), .rst(rst),
        .core_req_val(cn_core_req_val), .core_req_rdy(cn_core_req_rdy),
        .core_req_op(cn_core_req_op), .core_req_addr(cn_core_req_addr),
        .core_req_wdata(cn_core_req_wdata), .core_req_wstrb(cn_core_req_wstrb),
        .core_req_hart(cn_core_req_hart),
        .core_resp_val(cn_core_resp_val), .core_resp_rdy(cn_core_resp_rdy),
        .core_resp_rdata(cn_core_resp_rdata), .core_resp_scfail(cn_core_resp_scfail),
        .bank_req_val(cn_bank_req_val), .bank_req_rdy(cn_bank_req_rdy),
        .bank_req_op(cn_bank_req_op), .bank_req_addr(cn_bank_req_addr),
        .bank_req_wdata(cn_bank_req_wdata), .bank_req_wstrb(cn_bank_req_wstrb),
        .bank_req_hart(cn_bank_req_hart),
        .bank_resp_val(cn_bank_resp_val), .bank_resp_rdy(cn_bank_resp_rdy),
        .bank_resp_rdata(cn_bank_resp_rdata), .bank_resp_scfail(cn_bank_resp_scfail)
    );

    // --------------------------------------------------------- D-cache banks
    // With BANK_ID_ASSERT defined, a bank stops the simulation if it gets another bank's address.
    genvar b;
    generate for (b = 0; b < 4; b = b + 1) begin : g_dbank
        cache #(.P_CAPACITY(P_CACHE_CAP), .P_ASSOC(2),
                .P_NUM_BANKS(4), .P_BANK_ID(b)) u_dbank (
            .clk(clk), .rst(rst),
            .req_val(cn_bank_req_val[b]), .req_rdy(cn_bank_req_rdy[b]),
            .req_op(cn_bank_req_op[b*6 +: 6]), .req_addr(cn_bank_req_addr[b*32 +: 32]),
            .req_wdata(cn_bank_req_wdata[b*32 +: 32]),
            .req_wstrb(cn_bank_req_wstrb[b*4 +: 4]),
            .req_hart(cn_bank_req_hart[b*2 +: 2]),
            .resp_val(cn_bank_resp_val[b]), .resp_rdy(cn_bank_resp_rdy[b]),
            .resp_rdata(cn_bank_resp_rdata[b*32 +: 32]),
            .resp_sc_fail(cn_bank_resp_scfail[b]),
            .mem_req_val(dmemnet_up_req_val[b]), .mem_req_rdy(dmemnet_up_req_rdy[b]),
            .mem_req_we(dmemnet_up_req_we[b]),
            .mem_req_addr(dmemnet_up_req_addr[b*28 +: 28]),
            .mem_req_wline(dmemnet_up_req_wline[b*128 +: 128]),
            .mem_resp_val(db_mresp_val[b]),
            .mem_resp_rdy(db_mresp_rdy[b]),
            .mem_resp_rline(dmemnet_up_resp_rline[b*128 +: 128]),
            .svc_val(svc_val[b]), .svc_hart(svc_hart[b*2 +: 2]),
            .svc_op(svc_op[b*6 +: 6]), .svc_addr(svc_addr[b*32 +: 32]),
            .svc_data(svc_data[b*32 +: 32]), .svc_sc_success(svc_sc_success[b])
        );
    end endgenerate

    // -------------------------------------------------------------- memnets
    wire        memd_req_val, memd_req_rdy, memd_req_we, memd_resp_val, memd_resp_rdy;
    wire [31:4]  memd_req_addr;
    wire [127:0] memd_req_wline, memd_resp_rline;
    wire        memi_req_val, memi_req_rdy, memi_req_we, memi_resp_val, memi_resp_rdy;
    wire [31:4]  memi_req_addr;
    wire [127:0] memi_req_wline, memi_resp_rline;

    memnet u_memnet_d (
        .clk(clk), .rst(rst),
        .up_req_val(dmemnet_up_req_val), .up_req_rdy(dmemnet_up_req_rdy),
        .up_req_we(dmemnet_up_req_we), .up_req_addr(dmemnet_up_req_addr),
        .up_req_wline(dmemnet_up_req_wline),
        .up_resp_val(dmemnet_up_resp_val), .up_resp_rdy(dmemnet_up_resp_rdy),
        .up_resp_rline(dmemnet_up_resp_rline),
        .mem_req_val(memd_req_val), .mem_req_rdy(memd_req_rdy),
        .mem_req_we(memd_req_we), .mem_req_addr(memd_req_addr),
        .mem_req_wline(memd_req_wline),
        .mem_resp_val(memd_resp_val), .mem_resp_rdy(memd_resp_rdy),
        .mem_resp_rline(memd_resp_rline)
    );

    memnet u_memnet_i (
        .clk(clk), .rst(rst),
        .up_req_val(imemnet_up_req_val), .up_req_rdy(imemnet_up_req_rdy),
        .up_req_we(imemnet_up_req_we), .up_req_addr(imemnet_up_req_addr),
        .up_req_wline(imemnet_up_req_wline),
        .up_resp_val(imemnet_up_resp_val), .up_resp_rdy(imemnet_up_resp_rdy),
        .up_resp_rline(imemnet_up_resp_rline),
        .mem_req_val(memi_req_val), .mem_req_rdy(memi_req_rdy),
        .mem_req_we(memi_req_we), .mem_req_addr(memi_req_addr),
        .mem_req_wline(memi_req_wline),
        .mem_resp_val(memi_resp_val), .mem_resp_rdy(memi_resp_rdy),
        .mem_resp_rline(memi_resp_rline)
    );

    // ---------------------------------------------------------- peripherals
    wire        parb_req_val, parb_req_rdy, parb_req_we;
    wire [11:0] parb_req_addr;
    wire [31:0] parb_req_wdata;
    wire [3:0]  parb_req_wstrb;
    wire        parb_resp_val, parb_resp_rdy;
    wire [31:0] parb_resp_rdata;

    periph_arbiter4 u_parb (
        .clk(clk), .rst(rst),
        .req0_val(pp_req_val[0]), .req0_rdy(pp_req_rdy[0]), .req0_we(pp_req_we[0]),
        .req0_addr(pp_req_addr[0*12 +: 12]), .req0_wdata(pp_req_wdata[0*32 +: 32]),
        .req0_wstrb(pp_req_wstrb[0*4 +: 4]),
        .resp0_val(pp_resp_val[0]), .resp0_rdy(pp_resp_rdy[0]),
        .resp0_rdata(pp_resp_rdata[0*32 +: 32]),
        .req1_val(pp_req_val[1]), .req1_rdy(pp_req_rdy[1]), .req1_we(pp_req_we[1]),
        .req1_addr(pp_req_addr[1*12 +: 12]), .req1_wdata(pp_req_wdata[1*32 +: 32]),
        .req1_wstrb(pp_req_wstrb[1*4 +: 4]),
        .resp1_val(pp_resp_val[1]), .resp1_rdy(pp_resp_rdy[1]),
        .resp1_rdata(pp_resp_rdata[1*32 +: 32]),
        .req2_val(pp_req_val[2]), .req2_rdy(pp_req_rdy[2]), .req2_we(pp_req_we[2]),
        .req2_addr(pp_req_addr[2*12 +: 12]), .req2_wdata(pp_req_wdata[2*32 +: 32]),
        .req2_wstrb(pp_req_wstrb[2*4 +: 4]),
        .resp2_val(pp_resp_val[2]), .resp2_rdy(pp_resp_rdy[2]),
        .resp2_rdata(pp_resp_rdata[2*32 +: 32]),
        .req3_val(pp_req_val[3]), .req3_rdy(pp_req_rdy[3]), .req3_we(pp_req_we[3]),
        .req3_addr(pp_req_addr[3*12 +: 12]), .req3_wdata(pp_req_wdata[3*32 +: 32]),
        .req3_wstrb(pp_req_wstrb[3*4 +: 4]),
        .resp3_val(pp_resp_val[3]), .resp3_rdy(pp_resp_rdy[3]),
        .resp3_rdata(pp_resp_rdata[3*32 +: 32]),
        .p_req_val(parb_req_val), .p_req_rdy(parb_req_rdy), .p_req_we(parb_req_we),
        .p_req_addr(parb_req_addr), .p_req_wdata(parb_req_wdata),
        .p_req_wstrb(parb_req_wstrb),
        .p_resp_val(parb_resp_val), .p_resp_rdy(parb_resp_rdy),
        .p_resp_rdata(parb_resp_rdata),
        .svc_val(psvc_val), .svc_hart(psvc_hart), .svc_we(psvc_we),
        .svc_addr(psvc_addr), .svc_data(psvc_data)
    );

    // soc_ctrl is at 0x100-0x1FF, the timers at 0x200-0x2FF, the software interrupts at 0x300-0x3FF
    // and, with P_UART_REAL=1, the UART at 0x000-0x00F. Any other address reads 0 and ignores
    // writes (LEG_SHIM). The choice is registered when a request is accepted, because the address
    // may change before the response. With P_UART_REAL=0, uart_sel is a constant 0.
    localparam [1:0] LEG_SHIM = 2'd0, LEG_CTRL = 2'd1, LEG_UART = 2'd2, LEG_TIMER = 2'd3;
    // LEG_TIMER serves both the timers (0x200) and the software interrupts (0x300); addr[8] picks one.
    wire        timer_sel = (parb_req_addr[11:9] == 3'b001);
    wire        ctrl_sel = (parb_req_addr[11:8] == 4'h1);
    wire        uart_sel = (P_UART_REAL != 0) && (parb_req_addr[11:4] == 8'h00);
    wire [1:0]  leg_sel  = ctrl_sel ? LEG_CTRL
                         : uart_sel ? LEG_UART : timer_sel ? LEG_TIMER : LEG_SHIM;
    wire        ctrl_req_val, ctrl_req_rdy, ctrl_resp_val, ctrl_resp_rdy;
    wire [31:0] ctrl_resp_rdata;
    wire        ua_req_val, ua_req_rdy, ua_resp_val, ua_resp_rdy;
    wire [31:0] ua_resp_rdata;
    wire timer_req_rdy, timer_resp_val;
    wire [31:0] timer_resp_rdata;
    reg         route_pend_r;         // a request is in progress
    reg  [1:0]  route_leg_r;          // where it went
    wire        shim_resp_val = route_pend_r && (route_leg_r == LEG_SHIM);

    assign ctrl_req_val  = parb_req_val && (leg_sel == LEG_CTRL) && !route_pend_r;
    assign ua_req_val    = parb_req_val && (leg_sel == LEG_UART) && !route_pend_r;
    assign parb_req_rdy  = !route_pend_r &&
                           (leg_sel == LEG_CTRL ? ctrl_req_rdy
                          : leg_sel == LEG_UART ? ua_req_rdy
                          : leg_sel == LEG_TIMER ? timer_req_rdy : 1'b1);
    assign parb_resp_val = (route_leg_r == LEG_CTRL) ? ctrl_resp_val
                         : (route_leg_r == LEG_UART) ? ua_resp_val
                         : (route_leg_r == LEG_TIMER) ? timer_resp_val
                         : shim_resp_val;
    assign parb_resp_rdata = (route_leg_r == LEG_CTRL) ? ctrl_resp_rdata
                           : (route_leg_r == LEG_UART) ? ua_resp_rdata
                           : (route_leg_r == LEG_TIMER) ? timer_resp_rdata
                           : 32'd0;
    assign ctrl_resp_rdy = route_pend_r && (route_leg_r == LEG_CTRL) && parb_resp_rdy;
    assign ua_resp_rdy   = route_pend_r && (route_leg_r == LEG_UART) && parb_resp_rdy;

    always @(posedge clk) begin
        if (rst) begin
            route_pend_r <= 1'b0;
            route_leg_r  <= LEG_SHIM;
        end else if (!route_pend_r) begin
            if (parb_req_val && parb_req_rdy) begin
                route_pend_r <= 1'b1;
                route_leg_r  <= leg_sel;
            end
        end else if (parb_resp_val && parb_resp_rdy) begin
            route_pend_r <= 1'b0;
        end
    end

    // ----------------------------------------- timers and software interrupts
    // Which of the two a request went to is registered when it is accepted, like the leg.
    wire        msip_sel = parb_req_addr[8];      // 0x300-0x3FF
    reg         route_msip_r;
    wire        mt_req_rdy, mt_resp_val, ms_req_rdy, ms_resp_val;
    wire [31:0] mt_resp_rdata, ms_resp_rdata;
    wire        dev_req_val  = parb_req_val && (leg_sel == LEG_TIMER) && !route_pend_r;
    wire        dev_resp_rdy = route_pend_r && (route_leg_r == LEG_TIMER) && parb_resp_rdy;
    always @(posedge clk) begin
        if (rst)
            route_msip_r <= 1'b0;
        else if (dev_req_val && timer_req_rdy)
            route_msip_r <= msip_sel;
    end
    mtimer u_mtimer (
        .clk(clk), .rst(rst),
        .req_val(dev_req_val && !msip_sel),
        .req_rdy(mt_req_rdy), .req_we(parb_req_we),
        .req_addr(parb_req_addr[7:0]), .req_wdata(parb_req_wdata),
        .req_wstrb(parb_req_wstrb), .resp_val(mt_resp_val),
        .resp_rdy(dev_resp_rdy && !route_msip_r),
        .resp_rdata(mt_resp_rdata), .irq(timer_irq)
    );
    msip u_msip (
        .clk(clk), .rst(rst),
        .req_val(dev_req_val && msip_sel),
        .req_rdy(ms_req_rdy), .req_we(parb_req_we),
        .req_addr(parb_req_addr[7:0]), .req_wdata(parb_req_wdata),
        .req_wstrb(parb_req_wstrb), .resp_val(ms_resp_val),
        .resp_rdy(dev_resp_rdy && route_msip_r),
        .resp_rdata(ms_resp_rdata), .irq(soft_irq)
    );
    assign timer_req_rdy    = msip_sel ? ms_req_rdy : mt_req_rdy;
    assign timer_resp_val   = route_msip_r ? ms_resp_val : mt_resp_val;
    assign timer_resp_rdata = route_msip_r ? ms_resp_rdata : mt_resp_rdata;

    // ------------------------------------------------------------------ UART
    generate if (P_UART_REAL != 0) begin : g_uart
        wire        u_sel, u_ready;
        wire [3:0]  u_wstrb, u_addr;
        wire [31:0] u_wdata, u_rdata;
        uart_adapter u_uadapt (
            .clk(clk), .rst(rst),
            .req_val(ua_req_val), .req_rdy(ua_req_rdy),
            .req_we(parb_req_we), .req_addr(parb_req_addr[3:0]),
            .req_wdata(parb_req_wdata), .req_wstrb(parb_req_wstrb),
            .resp_val(ua_resp_val), .resp_rdy(ua_resp_rdy),
            .resp_rdata(ua_resp_rdata),
            .sel(u_sel), .ready(u_ready), .wstrb(u_wstrb), .addr(u_addr),
            .wdata(u_wdata), .rdata(u_rdata)
        );
        uart #(.CLK_DIV(P_UART_CLK_DIV), .RX_2K(P_UART_RX2K), .IRQ(1)) u_uart (
            .clk(clk), .rst_n(!rst),
            .sel(u_sel), .ready(u_ready), .wstrb(u_wstrb), .addr(u_addr),
            .wdata(u_wdata), .rdata(u_rdata),
            .tx(uart_tx), .rx(uart_rx), .irq(ext_irq)
        );
    end else begin : g_nouart
        assign ua_req_rdy    = 1'b1;   // never used: uart_sel is 0
        assign ua_resp_val   = 1'b0;
        assign ua_resp_rdata = 32'd0;
        assign uart_tx       = 1'b1;   // line idle
        assign ext_irq       = 1'b0;
    end endgenerate

    // With DDR3, LED 1 shows that the memory is ready instead of its GPIO bit.
    wire       calib_ok;
    wire [3:0] led_gpio;
    assign led = (P_DDR_REAL != 0)
               ? {led_gpio[3:2], calib_ok, led_gpio[0]}
               : led_gpio;

    soc_ctrl #(.VERSION(32'h0000_0004), .NUM_CORES(32'd4),
               .P_CALIB_EN(P_DDR_REAL)) u_ctrl (
        .clk(clk), .rst_n(!rst),
        .calib_status(calib_ok && (P_DDR_REAL != 0)),
        .req_val(ctrl_req_val), .req_rdy(ctrl_req_rdy),
        .req_we(parb_req_we), .req_addr(parb_req_addr[7:0]),
        .req_wdata(parb_req_wdata), .req_wstrb(parb_req_wstrb),
        .resp_val(ctrl_resp_val), .resp_rdy(ctrl_resp_rdy),
        .resp_rdata(ctrl_resp_rdata),
        .sim_exit_val(sim_exit_val), .sim_exit_code(sim_exit_code),
        .commit_pulse(commit_val),
        .led(led_gpio)
    );

    // ---------------------------------------------------------------- memory
    wire        boot_req_val, boot_req_we;
    wire [31:4]  boot_req_addr;
    wire [127:0] boot_req_wline, boot_resp_rline;
    wire        dw_req_val, dw_req_we;
    wire [31:4]  dw_req_addr;
    wire [127:0] dw_req_wline, dw_resp_rline;

    // The random delays. Each thr_* bit is the AND of two bits of a pseudo-random shift register,
    // so it is high about a quarter of the time.
`ifdef RING_DELAY_INJECT
    reg [31:0] inj_lfsr;
    reg        inj_en_r;
    always @(posedge clk)
        if (rst) begin
            inj_lfsr <= (inj_seed == 32'd0) ? 32'h1 : inj_seed;
            inj_en_r <= (inj_seed != 32'd0);
        end else begin
            inj_lfsr <= {inj_lfsr[30:0],
                        inj_lfsr[31]^inj_lfsr[21]^inj_lfsr[1]^inj_lfsr[0]};
        end
    wire thr_boot      = inj_en_r & inj_lfsr[3]  & inj_lfsr[7];   // memory requests
    wire thr_ddr       = inj_en_r & inj_lfsr[5]  & inj_lfsr[12];
    wire thr_boot_resp = inj_en_r & inj_lfsr[9]  & inj_lfsr[17];  // memory responses
    wire thr_ddr_resp  = inj_en_r & inj_lfsr[11] & inj_lfsr[23];
    // responses leaving the rings
    assign thr_cnr = {4{inj_en_r}} & { inj_lfsr[4]  & inj_lfsr[16],
                                       inj_lfsr[2]  & inj_lfsr[15],
                                       inj_lfsr[1]  & inj_lfsr[14],
                                       inj_lfsr[0]  & inj_lfsr[13] };
    assign thr_mir = {4{inj_en_r}} & { inj_lfsr[6]  & inj_lfsr[18],
                                       inj_lfsr[8]  & inj_lfsr[19],
                                       inj_lfsr[10] & inj_lfsr[20],
                                       inj_lfsr[21] & inj_lfsr[26] };
    assign thr_mdr = {4{inj_en_r}} & { inj_lfsr[22] & inj_lfsr[27],
                                       inj_lfsr[24] & inj_lfsr[28],
                                       inj_lfsr[25] & inj_lfsr[29],
                                       inj_lfsr[30] & inj_lfsr[31] };
    // count the cycles in which at least one of those was held back
    always @(posedge clk)
        if (rst) begin
            inj_ejstall_cn <= 32'd0;
            inj_ejstall_mi <= 32'd0;
            inj_ejstall_md <= 32'd0;
        end else begin
            inj_ejstall_cn <= inj_ejstall_cn
                + {31'd0, |(cn_core_resp_val    & split_cresp_rdy & thr_cnr)};
            inj_ejstall_mi <= inj_ejstall_mi
                + {31'd0, |(imemnet_up_resp_val & ic_mresp_rdy    & thr_mir)};
            inj_ejstall_md <= inj_ejstall_md
                + {31'd0, |(dmemnet_up_resp_val & db_mresp_rdy    & thr_mdr)};
        end
`else
    wire thr_boot = 1'b0;
    wire thr_ddr  = 1'b0;
    wire thr_boot_resp = 1'b0;
    wire thr_ddr_resp  = 1'b0;
    assign thr_cnr = 4'b0000;
    assign thr_mir = 4'b0000;
    assign thr_mdr = 4'b0000;
`endif
    // the memory requests and responses, with the delays applied
    wire bram_boot_val = boot_req_val & ~thr_boot;
    wire bram_boot_rdy;
    wire boot_req_rdy  = bram_boot_rdy & ~thr_boot;
    wire bram_dw_val   = dw_req_val & ~thr_ddr;
    wire bram_dw_rdy;
    wire dw_req_rdy    = bram_dw_rdy & ~thr_ddr;
    wire        bram_boot_resp_val, bram_boot_resp_rdy;   // memory side
    wire        arb_boot_resp_val,  arb_boot_resp_rdy;    // arbiter side
    wire        bram_dw_resp_val,   bram_dw_resp_rdy;
    wire        arb_dw_resp_val,    arb_dw_resp_rdy;
    assign arb_boot_resp_val  = bram_boot_resp_val & ~thr_boot_resp;
    assign bram_boot_resp_rdy = arb_boot_resp_rdy  & ~thr_boot_resp;
    assign arb_dw_resp_val    = bram_dw_resp_val   & ~thr_ddr_resp;
    assign bram_dw_resp_rdy   = arb_dw_resp_rdy    & ~thr_ddr_resp;

    mem_arbiter2 u_marb (
        .clk(clk), .rst(rst),
        .calib_ok(calib_ok),
        .req0_val(memi_req_val), .req0_rdy(memi_req_rdy),
        .req0_we(memi_req_we), .req0_addr(memi_req_addr),
        .req0_wline(memi_req_wline),
        .resp0_val(memi_resp_val), .resp0_rdy(memi_resp_rdy),
        .resp0_rline(memi_resp_rline),
        .req1_val(memd_req_val), .req1_rdy(memd_req_rdy),
        .req1_we(memd_req_we), .req1_addr(memd_req_addr),
        .req1_wline(memd_req_wline),
        .resp1_val(memd_resp_val), .resp1_rdy(memd_resp_rdy),
        .resp1_rline(memd_resp_rline),
        .boot_req_val(boot_req_val), .boot_req_rdy(boot_req_rdy),
        .boot_req_we(boot_req_we), .boot_req_addr(boot_req_addr),
        .boot_req_wline(boot_req_wline),
        .boot_resp_val(arb_boot_resp_val), .boot_resp_rdy(arb_boot_resp_rdy),
        .boot_resp_rline(boot_resp_rline),
        .ddr3_req_val(dw_req_val), .ddr3_req_rdy(dw_req_rdy),
        .ddr3_req_we(dw_req_we), .ddr3_req_addr(dw_req_addr),
        .ddr3_req_wline(dw_req_wline),
        .ddr3_resp_val(arb_dw_resp_val), .ddr3_resp_rdy(arb_dw_resp_rdy),
        .ddr3_resp_rline(dw_resp_rline)
    );

    bram_line #(.LINES(1024), .INIT_FILE(BOOT_INIT_FILE)) u_bootram ( // 16 KiB
        .clk(clk), .rst(rst),
        .req_val(bram_boot_val), .req_rdy(bram_boot_rdy),
        .req_we(boot_req_we), .req_line(boot_req_addr[13:4]),
        .req_wline(boot_req_wline),
        .resp_val(bram_boot_resp_val), .resp_rdy(bram_boot_resp_rdy),
        .resp_rline(boot_resp_rline)
    );

    generate if (P_DDR_REAL == 0) begin : g_ddrwin
        // a block RAM in place of DDR3; tests load it directly
        assign calib_ok = 1'b1;
        bram_line #(.LINES(DDR_LINES)) u_ddrwin (
            .clk(clk), .rst(rst),
            .req_val(bram_dw_val), .req_rdy(bram_dw_rdy),
            .req_we(dw_req_we),
            .req_line(dw_req_addr[4 +: $clog2(DDR_LINES)]),
            .req_wline(dw_req_wline),
            .resp_val(bram_dw_resp_val), .resp_rdy(bram_dw_resp_rdy),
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
            .req_val(bram_dw_val), .req_rdy(bram_dw_rdy),
            .req_we(dw_req_we), .req_addr(dw_req_addr),
            .req_wline(dw_req_wline),
            .resp_val(bram_dw_resp_val), .resp_rdy(bram_dw_resp_rdy),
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
`ifdef SYNTH_MIG
            .ddr3_dq(ddr3_dq), .ddr3_dqs_n(ddr3_dqs_n),
            .ddr3_dqs_p(ddr3_dqs_p), .ddr3_addr(ddr3_addr),
            .ddr3_ba(ddr3_ba), .ddr3_ras_n(ddr3_ras_n),
            .ddr3_cas_n(ddr3_cas_n), .ddr3_we_n(ddr3_we_n),
            .ddr3_reset_n(ddr3_reset_n), .ddr3_ck_p(ddr3_ck_p),
            .ddr3_ck_n(ddr3_ck_n), .ddr3_cke(ddr3_cke),
            .ddr3_cs_n(ddr3_cs_n), .ddr3_dm(ddr3_dm),
            .ddr3_odt(ddr3_odt),
            .mig_sys_clk(mig_sys_clk), .mig_clk_ref(mig_clk_ref),
`else
            .mig_sys_clk(1'b0), .mig_clk_ref(1'b0),
`endif
            // resetting the chip also resets the DDR3 controller
            .clk_in(clk), .rst_in_n(!rst), .ui_clk_ext(ui_clk_ext),
            .ui_clk(ui_clk), .ui_rst_n(ui_rdy), .calib_done(cal_done_ui),
            .mp_valid(mp_valid), .mp_we(mp_we), .mp_line(mp_line),
            .mp_wline(mp_wline), .mp_wen(mp_wen), .mp_ready(mp_ready),
            .mp_rvalid(mp_rvalid), .mp_rline(mp_rline), .mp_rrdy(mp_rrdy)
        );
    end endgenerate
endmodule
