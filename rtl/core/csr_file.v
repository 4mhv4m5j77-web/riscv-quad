`timescale 1 ns / 1 ps
// csr_file - the machine-mode CSRs. Reads are combinational.
//
//   mstatus                      MIE and MPIE only; MPP always reads 11 (machine mode)
//   mtvec                        direct mode only: bits [1:0] read 00
//   mepc                         bits [1:0] read 00
//   mcause, mscratch             32 bits, read/write
//   mcycle(h), minstret(h)       64-bit counters, read/write
//   misa                         reads RV32IMA; writes are ignored
//   mie                          MSIE, MTIE and MEIE (bits 3, 7 and 11): which interrupts to take
//   mip                          MSIP, MTIP and MEIP (the same bits): which are wanted now, whether
//                                or not they are taken; writes are ignored
//   mtval                        reads zero; writes are ignored
//   mhartid                      read-only, HART_ID
//   mvendorid, marchid, mimpid   read-only, zero
//
// No other CSR exists. This file never traps: it reports `exists` and `ro` for the address, and
// core.v raises the illegal-instruction trap.
module csr_file #(
    parameter [31:0] HART_ID = 32'd0
) (
    input  wire        clk,
    input  wire        rst,

    // interrupt requests
    input  wire        timer_irq,
    input  wire        soft_irq,
    input  wire        ext_irq,

    // read/write port. op: 01=csrrw 10=csrrs 11=csrrc. wen: this instruction writes the CSR
    // (csrrs and csrrc with rs1 = x0 do not).
    input  wire [11:0] addr,
    input  wire [1:0]  op,
    input  wire        wen,
    input  wire [31:0] wdata,      // rs1 or the immediate
    output reg  [31:0] rdata,
    output reg         exists,     // there is a CSR at addr
    output reg         ro,         // a write to addr must trap

    // counter ticks
    input  wire        tick_cycle,   // every cycle
    input  wire        tick_instret, // every retirement

    // trap entry and mret, at most one per cycle
    input  wire        trap_en,
    input  wire [31:2] trap_pc,     // a PC is always 4-aligned
    input  wire [31:0] trap_cause,
    input  wire        mret_en,
    output wire [31:0] mtvec_base,   // trap redirect target
    output wire [31:0] mepc_out,     // mret redirect target
    output wire        mie_out,      // mstatus.MIE: interrupts are on
    output wire        irq_elig,     // an interrupt request is on whose mie bit is set
    output wire [31:0] irq_cause     // its mcause: external first, then software, then timer
);
    // CSR addresses
    localparam [11:0] A_MSTATUS  = 12'h300, A_MISA     = 12'h301;
    localparam [11:0] A_MIE      = 12'h304, A_MTVEC    = 12'h305;
    localparam [11:0] A_MSCRATCH = 12'h340, A_MEPC     = 12'h341;
    localparam [11:0] A_MCAUSE   = 12'h342, A_MTVAL    = 12'h343;
    localparam [11:0] A_MIP      = 12'h344;
    localparam [11:0] A_MCYCLE   = 12'hB00, A_MINSTRET = 12'hB02;
    localparam [11:0] A_MCYCLEH  = 12'hB80, A_MINSTRETH = 12'hB82;
    localparam [11:0] A_MVENDORID = 12'hF11, A_MARCHID = 12'hF12;
    localparam [11:0] A_MIMPID   = 12'hF13, A_MHARTID  = 12'hF14;

    localparam [31:0] MISA_VAL = 32'h4000_1101;

    reg        mie_r, mpie_r;
    reg        mtie_r, msie_r, meie_r;   // mie bits 7, 3, 11
    wire       mtie_q = mtie_r, msie_q = msie_r, meie_q = meie_r;
    wire       mtip_q = timer_irq, msip_q = soft_irq, meip_q = ext_irq;
    reg [31:2] mtvec_r;
    reg [31:2] mepc_r;
    reg [31:0] mcause_r, mscratch_r;
    reg [63:0] mcycle_r, minstret_r;

    assign mtvec_base = {mtvec_r, 2'b00};
    assign mepc_out   = {mepc_r, 2'b00};
    assign mie_out    = mie_r;

    wire   mei_elig   = meip_q && meie_q;
    wire   msi_elig   = msip_q && msie_q;
    assign irq_elig   = mei_elig || msi_elig || (mtip_q && mtie_q);
    assign irq_cause  = mei_elig ? 32'h8000_000B
                      : msi_elig ? 32'h8000_0003 : 32'h8000_0007;

    wire [31:0] mstatus_val = {19'd0, 2'b11, 3'd0, mpie_r, 3'd0, mie_r, 3'd0};

    always @(*) begin
        exists = 1'b1;
        ro     = (addr[11:10] == 2'b11);  // 0xC00 to 0xFFF are read-only addresses
        case (addr)
            A_MSTATUS:   rdata = mstatus_val;
            A_MISA:      rdata = MISA_VAL;
            A_MIE:       rdata = {20'd0, meie_q, 3'd0, mtie_q, 3'd0, msie_q, 3'd0};
            A_MTVEC:     rdata = {mtvec_r, 2'b00};
            A_MSCRATCH:  rdata = mscratch_r;
            A_MEPC:      rdata = {mepc_r, 2'b00};
            A_MCAUSE:    rdata = mcause_r;
            A_MTVAL:     rdata = 32'd0;
            A_MIP:       rdata = {20'd0, meip_q, 3'd0, mtip_q, 3'd0, msip_q, 3'd0};
            A_MCYCLE:    rdata = mcycle_r[31:0];
            A_MCYCLEH:   rdata = mcycle_r[63:32];
            A_MINSTRET:  rdata = minstret_r[31:0];
            A_MINSTRETH: rdata = minstret_r[63:32];
            A_MVENDORID: rdata = 32'd0;
            A_MARCHID:   rdata = 32'd0;
            A_MIMPID:    rdata = 32'd0;
            A_MHARTID:   rdata = HART_ID;
            default: begin rdata = 32'd0; exists = 1'b0; end
        endcase
    end

    // the value to write
    wire [31:0] wval = (op == 2'b01) ? wdata
                     : (op == 2'b10) ? (rdata | wdata)
                     :                 (rdata & ~wdata);
    // core.v asserts wen only for an access that does not trap; the other terms repeat that rule
    wire do_write = wen && exists && !ro && !trap_en;

    // the three mie bits; reset clears them
    always @(posedge clk) begin
        if (rst) begin
            mtie_r <= 1'b0;
            msie_r <= 1'b0;
            meie_r <= 1'b0;
        end else if (do_write && (addr == A_MIE)) begin
            mtie_r <= wval[7];
            msie_r <= wval[3];
            meie_r <= wval[11];
        end
    end

    always @(posedge clk) begin
        if (rst) begin
            mie_r <= 1'b0; mpie_r <= 1'b0;
            mtvec_r <= 30'd0; mepc_r <= 30'd0;
            mcause_r <= 32'd0; mscratch_r <= 32'd0;
            mcycle_r <= 64'd0; minstret_r <= 64'd0;
        end else begin
            // a CSR write further down overrides the tick
            if (tick_cycle)   mcycle_r   <= mcycle_r + 64'd1;
            if (tick_instret) minstret_r <= minstret_r + 64'd1;

            if (trap_en) begin
                mepc_r   <= trap_pc;
                mcause_r <= trap_cause;
                mpie_r   <= mie_r;
                mie_r    <= 1'b0;
            end else if (mret_en) begin
                mie_r  <= mpie_r;
                mpie_r <= 1'b1;
            end

            if (do_write) begin
                case (addr)
                    A_MSTATUS:  begin mie_r <= wval[3]; mpie_r <= wval[7]; end
                    A_MTVEC:    mtvec_r <= wval[31:2];   // bits [1:0] stay 00
                    A_MSCRATCH: mscratch_r <= wval;
                    A_MEPC:     mepc_r <= wval[31:2];    // bits [1:0] stay 00
                    A_MCAUSE:   mcause_r <= wval;
                    A_MCYCLE:   mcycle_r[31:0] <= wval;
                    A_MCYCLEH:  mcycle_r[63:32] <= wval;
                    // Not exact: the instruction doing the write, and an older one still in M,
                    // retire after it and are counted on top of the new value.
                    A_MINSTRET:  minstret_r[31:0] <= wval;
                    A_MINSTRETH: minstret_r[63:32] <= wval;
                    default: ;  // misa, mip and mtval ignore writes
                endcase
            end
        end
    end
endmodule
