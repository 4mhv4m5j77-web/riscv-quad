`timescale 1 ns / 1 ps
// core - one RISC-V hart: RV32IMA with Zicsr, Zba and Zbb. Machine mode only.
//
// A five-stage, in-order, single-issue pipeline: F (fetch), D (decode, register read), X
// (execute), M (memory), W (register write).
//   - Results are bypassed to D from X, M and W. Data from memory arrives in M, and a mul or div
//     result takes several cycles; an instruction that needs one waits in D.
//   - jal redirects fetch from D; taken branches, jalr, traps and mret redirect it from X.
//   - Each memory port has at most one request outstanding. A dmem request leaves from X and its
//     response arrives in M.
//   - FENCE is a no-op: each core has at most one memory request outstanding and all four share
//     one data cache, so memory operations are already seen in program order.
//   - Every trap is raised in X. The instruction then does nothing else: no memory request, no
//     register or CSR write, no commit. Misaligned loads, stores and jumps trap.
//   - An interrupt is taken between two instructions. D holds its instruction until X, M and W are
//     empty; then the trap handler runs instead, and mepc is the address of the held instruction.
//   - CSRs are also written in X. Nothing older can still trap by then, so no write is ever
//     undone. But minstret counts instructions in W, so a read in X can miss the two that are
//     ahead of it.
module core #(
    parameter [31:0] RESET_PC = 32'h0000_0000,
    parameter [31:0] HART_ID  = 32'd0     // the value of mhartid
) (
    input  wire        clk,
    input  wire        rst,

    // interrupt requests: each stays high for as long as it is wanted
    input  wire        timer_irq,
    input  wire        soft_irq,         // from another core
    input  wire        ext_irq,          // from a device

    // imem: instruction fetch, read-only
    output wire        imem_req_val,
    input  wire        imem_req_rdy,
    output wire [31:0] imem_req_addr,
    input  wire        imem_resp_val,
    output wire        imem_resp_rdy,
    input  wire [31:0] imem_resp_data,

    // dmem: data. op: 0=READ 1=WRITE 2=LR 3=SC, {1,funct5}=AMO (the codes of cache.v).
    output wire        dmem_req_val,
    input  wire        dmem_req_rdy,
    output wire [5:0]  dmem_req_op,
    output wire [31:0] dmem_req_addr,   // word-aligned
    // 1 = the request is for the device page, 0xF000_0xxx. When dmem_req_val is high it agrees
    // with dmem_req_addr, but it does not wait for the address adder. Route on this bit, so that
    // dmem_req_rdy does not wait for the adder either.
    output wire        dmem_req_periph,
    output wire [31:0] dmem_req_wdata,
    output wire [3:0]  dmem_req_wstrb,   // which bytes to write; 0 for READ and LR
    input  wire        dmem_resp_val,
    output wire        dmem_resp_rdy,
    input  wire [31:0] dmem_resp_data,
    input  wire        dmem_resp_sc_fail,  // SC only: 1 = failed, nothing written

    // commit trace, for simulation: one beat per completed instruction
    output wire        commit_val,
    output wire [31:0] commit_pc,
    output wire [31:0] commit_inst,
    output wire        commit_wen,
    output wire [4:0]  commit_waddr,
    output wire [31:0] commit_wdata
);

    // ------------------------------------------------------------- encodings
    // ALU functions (as in alu.v)
    localparam [3:0] FN_ADD  = 4'd0,  FN_SUB  = 4'd1,  FN_AND = 4'd2;
    localparam [3:0] FN_OR   = 4'd3,  FN_XOR  = 4'd4,  FN_SLT = 4'd5;
    localparam [3:0] FN_SLTU = 4'd6,  FN_SLL  = 4'd7,  FN_SRL = 4'd8;
    localparam [3:0] FN_SRA  = 4'd9,  FN_CP0 = 4'd10, FN_CP1 = 4'd11;
    // immediate types (as in imm_gen.v)
    localparam [2:0] IMM_I = 3'd0, IMM_S = 3'd1, IMM_B = 3'd2;
    localparam [2:0] IMM_U = 3'd3, IMM_J = 3'd4, IMM_Z = 3'd5;
    // branch types
    localparam [2:0] BR_NONE = 3'd0, BR_EQ = 3'd1, BR_NE = 3'd2;
    localparam [2:0] BR_LT   = 3'd3, BR_GE = 3'd4, BR_LTU = 3'd5, BR_GEU = 3'd6;
    // ALU operand selects
    localparam [1:0] OP0_RS1 = 2'd0, OP0_PC = 2'd1, OP0_Z = 2'd2;
    localparam [1:0] OP1_RS2 = 2'd0, OP1_IMM = 2'd1;

    // ------------------------------------------------------------ fetch unit
    reg  [31:0] pc_r;        // next PC to fetch
    reg         fpend_r;     // a fetch is outstanding
    reg  [31:0] fpc_r;       // its PC
    reg         fdrop_r;     // it is on the wrong path: drop its response

    // D-stage registers and redirects (declared here because fetch uses them)
    reg         val_D;
    reg  [31:0] pc_D, inst_D;
    reg         poison_D;          // a bad PC instead of an instruction, see below
    reg         redirected_D;      // the jal in D has already redirected fetch
    reg         redirected_X;      // so has the branch or jalr in X

    wire stall_D, stall_X, stall_M;
    // interrupts (see irq_take, in the X stage)
    wire csr_mie_out, csr_irq_elig;
    wire [31:0] csr_irq_cause;
    wire irq_hold = !rst && csr_irq_elig && csr_mie_out;  // one is wanted and allowed: D holds
    // D waits behind a CSR write. The write may allow an interrupt, and then the instruction in D
    // must not run first.
    wire i4_stall;
    wire irq_take;
    wire squash_D;                 // a redirect from X kills D
    wire redirect_D_pulse, redirect_X_pulse;
    wire [31:0] tgt_D, tgt_X;
    wire redirect_any = redirect_D_pulse || redirect_X_pulse;
    wire [31:0] redirect_tgt = redirect_X_pulse ? tgt_X : tgt_D;  // X is older

    // take a response if it is on the wrong path (and drop it), or if D has room for it
    wire d_can_accept = !val_D || !stall_D;
    wire resp_wrongpath = fdrop_r || redirect_any;
    assign imem_resp_rdy = resp_wrongpath || d_can_accept;
    wire resp_fire = imem_resp_val && imem_resp_rdy;

    // Code runs only from boot RAM (below 0x4000) and DDR3 (0x4xxx_xxxx). A PC anywhere else is
    // never fetched. Instead, when no fetch is outstanding, a "poison" bubble carrying that PC
    // goes into D. It traps in X with cause 1. Fetch then waits for a redirect.
    wire [31:0] fetch_pc = redirect_any ? redirect_tgt : pc_r;
    // Timing: each possible next PC gets its own range check and the results are muxed, so that
    // the check does not come after the PC mux.
    wire exec_tgt_X_fw, exec_tgt_D_fw;          // assigned below
    wire exec_pc_r = (pc_r < 32'h0000_4000) || (pc_r[31:28] == 4'h4);
    wire pc_executable = redirect_any
                       ? (redirect_X_pulse ? exec_tgt_X_fw : exec_tgt_D_fw)
                       : exec_pc_r;
    reg  poison_sent_r;                 // poison sent, waiting for a redirect
    wire lock_v_fw;                     // = lock_v_r, below
    wire poison_inject = !rst && !pc_executable && !poison_sent_r &&
                         !fpend_r && !lock_v_fw && d_can_accept && !redirect_any;

    // Issue. A response taken this cycle makes room for the next request. A request that is
    // waiting for imem_req_rdy must not change, even if a redirect arrives: the lock holds its
    // address. The redirect marks it as wrong-path, and pc_r keeps the redirect target for the
    // next request.
    reg         lock_v_r;        // a request is waiting
    reg  [31:0] lock_addr_r;
    reg         lock_wrong_r;    // a redirect arrived while it waited
    assign lock_v_fw = lock_v_r;
    wire slot_free = !fpend_r || resp_fire;
    wire [31:0] offer_addr = lock_v_r ? lock_addr_r : fetch_pc;
    assign imem_req_val  = !rst && (lock_v_r || (slot_free && pc_executable));
    assign imem_req_addr = offer_addr;
    wire req_fire = imem_req_val && imem_req_rdy;
    // Was the accepted request on the wrong path? One that did not wait already carries the
    // target of this cycle's redirect.
    wire accept_wrong = lock_wrong_r || (redirect_any && lock_v_r);

    always @(posedge clk) begin
        if (rst) begin
            pc_r    <= RESET_PC;
            fpend_r <= 1'b0;
            fpc_r   <= 32'd0;
            fdrop_r <= 1'b0;
            poison_sent_r <= 1'b0;
            lock_v_r <= 1'b0;
            lock_addr_r <= 32'd0;
            lock_wrong_r <= 1'b0;
        end else begin
            if (req_fire && !accept_wrong)
                pc_r <= offer_addr + 32'd4;
            else if (redirect_any)
                pc_r <= redirect_tgt;

            // the lock
            if (req_fire) begin
                lock_v_r <= 1'b0;
                lock_wrong_r <= 1'b0;
            end else if (imem_req_val && !imem_req_rdy) begin
                lock_v_r    <= 1'b1;
                lock_addr_r <= offer_addr;
                if (redirect_any && lock_v_r)
                    lock_wrong_r <= 1'b1;
            end

            if (req_fire) begin
                fpend_r <= 1'b1;
                fpc_r   <= offer_addr;
                fdrop_r <= accept_wrong;  // wrong-path: drop the response
            end else if (resp_fire) begin
                fpend_r <= 1'b0;
                fdrop_r <= 1'b0;
            end else if (redirect_any && fpend_r) begin
                fdrop_r <= 1'b1;          // the outstanding fetch is wrong-path now
            end

            // one poison per bad PC; any redirect, such as its own trap, restarts fetch
            if (redirect_any)      poison_sent_r <= 1'b0;
            else if (poison_inject) poison_sent_r <= 1'b1;
        end
    end

    // ---------------------------------------------------------------- D stage
    wire d_take_inst = resp_fire && !resp_wrongpath;

    always @(posedge clk) begin
        if (rst) begin
            val_D  <= 1'b0;
            pc_D   <= 32'd0;
            inst_D <= 32'd0;
            poison_D <= 1'b0;
            redirected_D <= 1'b0;
        end else begin
            if (squash_D) begin
                // an instruction arriving now is dropped too, see resp_wrongpath
                val_D <= 1'b0;
                poison_D <= 1'b0;
                redirected_D <= 1'b0;
            end else if (d_take_inst) begin
                val_D  <= 1'b1;
                pc_D   <= fpc_r;
                inst_D <= imem_resp_data;
                poison_D <= 1'b0;
                redirected_D <= 1'b0;
            end else if (poison_inject) begin
                val_D  <= 1'b1;
                pc_D   <= fetch_pc;
                inst_D <= 32'd0;
                poison_D <= 1'b1;
                redirected_D <= 1'b0;
            end else if (val_D && !stall_D) begin
                val_D <= 1'b0;                        // moved on to X
                poison_D <= 1'b0;
                redirected_D <= 1'b0;
            end else if (redirect_D_pulse) begin
                redirected_D <= 1'b1;                 // jal stays in D: redirect only once
            end
        end
    end

    // decode
    wire [6:0] opcode = inst_D[6:0];
    wire [2:0] funct3 = inst_D[14:12];
    wire [6:0] funct7 = inst_D[31:25];
    wire [4:0] rs1 = inst_D[19:15];
    wire [4:0] rs2 = inst_D[24:20];
    wire [4:0] rd  = inst_D[11:7];

    reg        d_legal;
    reg        d_rs1_en, d_rs2_en, d_wen;
    reg [1:0]  d_op0_sel, d_op1_sel;
    reg [2:0]  d_imm_type;
    reg [3:0]  d_alu_fn;
    reg [2:0]  d_br;
    reg        d_jal, d_jalr, d_load, d_store, d_link;
    reg [1:0]  d_lsize;
    reg        d_lsign;
    reg        d_md, d_md_isdiv;   // mul/div
    reg        d_csr, d_csr_imm, d_csr_wen;   // CSR instructions
    reg [1:0]  d_csr_op;                      // 01=csrrw 10=csrrs 11=csrrc
    reg        d_ecall, d_ebreak, d_mret;
    reg        d_amo, d_lr, d_sc;             // atomics
    reg [4:0]  d_a_funct5;
    reg        d_b;                           // Zba/Zbb (bext.v)
    reg [4:0]  d_b_fn;

    always @(*) begin
        d_legal = 1'b1;
        d_rs1_en = 1'b0; d_rs2_en = 1'b0; d_wen = 1'b0;
        d_op0_sel = OP0_RS1; d_op1_sel = OP1_IMM;
        d_imm_type = IMM_I; d_alu_fn = FN_ADD; d_br = BR_NONE;
        d_jal = 1'b0; d_jalr = 1'b0; d_load = 1'b0; d_store = 1'b0;
        d_link = 1'b0; d_lsize = 2'd2; d_lsign = 1'b1;
        d_md = 1'b0; d_md_isdiv = 1'b0;
        d_csr = 1'b0; d_csr_imm = 1'b0; d_csr_wen = 1'b0; d_csr_op = 2'b00;
        d_ecall = 1'b0; d_ebreak = 1'b0; d_mret = 1'b0;
        d_amo = 1'b0; d_lr = 1'b0; d_sc = 1'b0; d_a_funct5 = 5'd0;
        d_b = 1'b0; d_b_fn = 5'd0;
        case (opcode)
            7'b0110111: begin // lui
                d_wen = 1'b1; d_imm_type = IMM_U; d_op0_sel = OP0_Z;
                d_alu_fn = FN_CP1;
            end
            7'b0010111: begin // auipc
                d_wen = 1'b1; d_imm_type = IMM_U; d_op0_sel = OP0_PC;
                d_alu_fn = FN_ADD;
            end
            7'b1101111: begin // jal
                d_wen = 1'b1; d_imm_type = IMM_J; d_jal = 1'b1; d_link = 1'b1;
            end
            7'b1100111: begin // jalr
                if (funct3 == 3'b000) begin
                    d_wen = 1'b1; d_rs1_en = 1'b1; d_jalr = 1'b1; d_link = 1'b1;
                    d_alu_fn = FN_ADD;  // the ALU computes the target; rd gets the link
                end else d_legal = 1'b0;
            end
            7'b1100011: begin // branches
                d_rs1_en = 1'b1; d_rs2_en = 1'b1; d_imm_type = IMM_B;
                d_op1_sel = OP1_RS2;
                case (funct3)
                    3'b000: d_br = BR_EQ;
                    3'b001: d_br = BR_NE;
                    3'b100: d_br = BR_LT;
                    3'b101: d_br = BR_GE;
                    3'b110: d_br = BR_LTU;
                    3'b111: d_br = BR_GEU;
                    default: d_legal = 1'b0;
                endcase
            end
            7'b0000011: begin // loads
                d_wen = 1'b1; d_rs1_en = 1'b1; d_load = 1'b1;
                case (funct3)
                    3'b000: begin d_lsize = 2'd0; d_lsign = 1'b1; end // lb
                    3'b001: begin d_lsize = 2'd1; d_lsign = 1'b1; end // lh
                    3'b010: begin d_lsize = 2'd2; d_lsign = 1'b1; end // lw
                    3'b100: begin d_lsize = 2'd0; d_lsign = 1'b0; end // lbu
                    3'b101: begin d_lsize = 2'd1; d_lsign = 1'b0; end // lhu
                    default: d_legal = 1'b0;
                endcase
            end
            7'b0100011: begin // stores
                d_rs1_en = 1'b1; d_rs2_en = 1'b1; d_store = 1'b1;
                d_imm_type = IMM_S;
                case (funct3)
                    3'b000: d_lsize = 2'd0;
                    3'b001: d_lsize = 2'd1;
                    3'b010: d_lsize = 2'd2;
                    default: d_legal = 1'b0;
                endcase
            end
            7'b0010011: begin // op-imm
                d_wen = 1'b1; d_rs1_en = 1'b1;
                case (funct3)
                    3'b000: d_alu_fn = FN_ADD;
                    3'b010: d_alu_fn = FN_SLT;
                    3'b011: d_alu_fn = FN_SLTU;
                    3'b100: d_alu_fn = FN_XOR;
                    3'b110: d_alu_fn = FN_OR;
                    3'b111: d_alu_fn = FN_AND;
                    3'b001: begin
                        d_alu_fn = FN_SLL;
                        if (funct7 == 7'b0000000) ;
                        else if (funct7 == 7'b0110000) begin   // Zbb; the rs2 field selects
                            d_b = 1'b1;
                            case (rs2)
                                5'b00000: d_b_fn = 5'd3;   // clz
                                5'b00001: d_b_fn = 5'd4;   // ctz
                                5'b00010: d_b_fn = 5'd5;   // cpop
                                5'b00100: d_b_fn = 5'd10;  // sext.b
                                5'b00101: d_b_fn = 5'd11;  // sext.h
                                default: begin d_b = 1'b0; d_legal = 1'b0; end
                            endcase
                        end else d_legal = 1'b0;
                    end
                    3'b101: begin
                        if (funct7 == 7'b0000000) d_alu_fn = FN_SRL;
                        else if (funct7 == 7'b0100000) d_alu_fn = FN_SRA;
                        else if (funct7 == 7'b0110000) begin d_b = 1'b1; d_b_fn = 5'd14; end  // rori
                        else if (inst_D[31:20] == 12'b0010100_00111) begin d_b = 1'b1; d_b_fn = 5'd15; end // orc.b
                        else if (inst_D[31:20] == 12'b0110100_11000) begin d_b = 1'b1; d_b_fn = 5'd16; end // rev8
                        else d_legal = 1'b0;
                    end
                    default: d_legal = 1'b0;
                endcase
            end
            7'b0110011: begin // op
                d_wen = 1'b1; d_rs1_en = 1'b1; d_rs2_en = 1'b1;
                d_op1_sel = OP1_RS2;
                if (funct7 == 7'b0000001) begin // M extension
                    d_md = 1'b1;
                    d_md_isdiv = funct3[2];
                end else
                case ({funct7, funct3})
                    {7'b0000000, 3'b000}: d_alu_fn = FN_ADD;
                    {7'b0100000, 3'b000}: d_alu_fn = FN_SUB;
                    {7'b0000000, 3'b001}: d_alu_fn = FN_SLL;
                    {7'b0000000, 3'b010}: d_alu_fn = FN_SLT;
                    {7'b0000000, 3'b011}: d_alu_fn = FN_SLTU;
                    {7'b0000000, 3'b100}: d_alu_fn = FN_XOR;
                    {7'b0000000, 3'b101}: d_alu_fn = FN_SRL;
                    {7'b0100000, 3'b101}: d_alu_fn = FN_SRA;
                    {7'b0000000, 3'b110}: d_alu_fn = FN_OR;
                    {7'b0000000, 3'b111}: d_alu_fn = FN_AND;
                    // Zba and Zbb; the numbers are the function codes in bext.v
                    {7'b0100000, 3'b111}: begin d_b = 1'b1; d_b_fn = 5'd0;  end // andn
                    {7'b0100000, 3'b110}: begin d_b = 1'b1; d_b_fn = 5'd1;  end // orn
                    {7'b0100000, 3'b100}: begin d_b = 1'b1; d_b_fn = 5'd2;  end // xnor
                    {7'b0000101, 3'b110}: begin d_b = 1'b1; d_b_fn = 5'd6;  end // max
                    {7'b0000101, 3'b111}: begin d_b = 1'b1; d_b_fn = 5'd7;  end // maxu
                    {7'b0000101, 3'b100}: begin d_b = 1'b1; d_b_fn = 5'd8;  end // min
                    {7'b0000101, 3'b101}: begin d_b = 1'b1; d_b_fn = 5'd9;  end // minu
                    {7'b0110000, 3'b001}: begin d_b = 1'b1; d_b_fn = 5'd13; end // rol
                    {7'b0110000, 3'b101}: begin d_b = 1'b1; d_b_fn = 5'd14; end // ror
                    {7'b0010000, 3'b010}: begin d_b = 1'b1; d_b_fn = 5'd17; end // sh1add
                    {7'b0010000, 3'b100}: begin d_b = 1'b1; d_b_fn = 5'd18; end // sh2add
                    {7'b0010000, 3'b110}: begin d_b = 1'b1; d_b_fn = 5'd19; end // sh3add
                    {7'b0000100, 3'b100}: begin // zext.h (rs2 = 0)
                        if (rs2 == 5'd0) begin d_b = 1'b1; d_b_fn = 5'd12; end
                        else d_legal = 1'b0;
                    end
                    default: d_legal = 1'b0;
                endcase
            end
            7'b0001111: begin
                // fence and fence.tso do nothing, whatever their other fields; fence.i is illegal
                if (funct3 != 3'b000) d_legal = 1'b0;
            end
            7'b0101111: begin // atomics
                // An atomic uses dmem like a load: request from X, response in M. The aq and rl
                // bits are ignored (see FENCE at the top).
                if (funct3 != 3'b010) d_legal = 1'b0;   // .w only
                else begin
                    d_rs1_en = 1'b1; d_wen = 1'b1;
                    d_a_funct5 = funct7[6:2];
                    d_alu_fn = FN_CP0;                  // address = rs1
                    d_lsize = 2'd2;
                    case (funct7[6:2])
                        5'b00010: begin                  // lr.w: rs2 must be 0
                            if (rs2 != 5'd0) d_legal = 1'b0;
                            else d_lr = 1'b1;
                        end
                        5'b00011: begin d_sc = 1'b1; d_rs2_en = 1'b1; end
                        5'b00001, 5'b00000, 5'b00100, 5'b01100, 5'b01000,
                        5'b10000, 5'b10100, 5'b11000, 5'b11100: begin
                            d_amo = 1'b1; d_rs2_en = 1'b1;
                        end
                        default: d_legal = 1'b0;
                    endcase
                end
            end
            7'b1110011: begin // system
                if (funct3 == 3'b000) begin
                    case (inst_D)
                        32'h0000_0073: d_ecall  = 1'b1;
                        32'h0010_0073: d_ebreak = 1'b1;
                        32'h3020_0073: d_mret   = 1'b1;
                        32'h1050_0073: ;           // wfi does nothing
                        default: d_legal = 1'b0;
                    endcase
                end else if (funct3 == 3'b100) begin
                    d_legal = 1'b0;
                end else begin
                    // CSR instructions
                    d_csr = 1'b1;
                    d_wen = 1'b1;                    // rd gets the old value
                    d_csr_op  = funct3[1:0];
                    d_csr_imm = funct3[2];
                    d_rs1_en  = !funct3[2];          // register forms read rs1
                    d_imm_type = IMM_Z;
                    // csrrw always writes; csrrs and csrrc only if rs1 (or the immediate) is not 0
                    d_csr_wen = (funct3[1:0] == 2'b01) || (rs1 != 5'd0);
                end
            end
            default: d_legal = 1'b0; // illegal instruction
        endcase
    end
    wire d_wen_eff = d_wen && (rd != 5'd0);  // x0 is never written

    // immediates
    wire [31:0] imm_D;
    imm_gen u_imm (.inst(inst_D[31:7]), .imm_type(d_imm_type), .imm(imm_D));

    // register read
    wire [31:0] rf_rs1, rf_rs2;

    // ---------------------------------------------------------------- X stage
    reg         val_X;
    reg  [31:0] pc_X, inst_X;
    reg  [31:0] op0_X, op1_X, sdata_X, imm_X;
    reg  [3:0]  alu_fn_X;
    reg  [2:0]  br_X;
    reg         jalr_X, link_X, load_X, store_X, wen_X;
    reg  [4:0]  rd_X;
    reg  [1:0]  lsize_X;
    reg         lsign_X;
    reg         md_X, md_isdiv_X;   // mul/div, waiting in X for its result
    reg         poison_X, illegal_X, ecall_X, ebreak_X, mret_X, jalmis_X;
    reg         csr_X, csr_wen_X;
    assign i4_stall = val_X && csr_X && csr_wen_X;
    reg  [1:0]  csr_op_X;
    reg  [31:0] csr_wdata_X;
    reg         amo_X, lr_X, sc_X;      // atomics
    reg  [4:0]  a_funct5_X;
    reg         b_X;                // Zba/Zbb
    reg  [4:0]  b_fn_X;

    // M and W registers (declared here for the bypass network)
    reg         val_M;
    reg  [31:0] pc_M, inst_M;
    reg         wen_M, load_M, store_M;
    reg         a_word_M, sc_M;    // lr or AMO; an sc that went to memory
    reg  [4:0]  rd_M;
    reg  [31:0] result_M;
    reg  [1:0]  laddr_M, lsize_M;
    reg         lsign_M;
    reg         val_W;
    reg  [31:0] pc_W, inst_W, wdata_W;
    reg         wen_W;
    reg  [4:0]  rd_W;

    wire [31:0] alu_out_X;
    wire [31:0] b_out_X;
    wire [31:0] link_X_val = pc_X + 32'd4;
    // mul/div result (the units are below)
    wire        md_resp_val;
    wire [31:0] md_resp_result;
    // the result in X (not valid for loads, atomics, or a mul/div that is still running)
    wire [31:0] csr_rdata_fw;   // from csr_file, below
    wire        sc_corefail_fw; // this sc fails in the core, see below
    wire [31:0] x_early = sc_corefail_fw ? 32'd1
                        : csr_X ? csr_rdata_fw
                        : md_X ? md_resp_result
                        : link_X ? link_X_val
                        : b_X ? b_out_X : alu_out_X;

    // Bypass network, youngest first. Loads and atomics have no result in X. (An sc that fails in
    // the core does, but it is treated like the others.)
    wire x_no_byp = load_X || lr_X || sc_X || amo_X;
    wire byp_x_rs1 = val_X && wen_X && !x_no_byp && (rd_X == rs1);
    wire byp_m_rs1 = val_M && wen_M && (rd_M == rs1);
    wire byp_w_rs1 = val_W && wen_W && (rd_W == rs1);
    wire byp_x_rs2 = val_X && wen_X && !x_no_byp && (rd_X == rs2);
    wire byp_m_rs2 = val_M && wen_M && (rd_M == rs2);
    wire byp_w_rs2 = val_W && wen_W && (rd_W == rs2);

    // the result in M, memory data included
    wire [31:0] m_final;

    wire [31:0] rs1_byp = (rs1 == 5'd0) ? 32'd0
                        : byp_x_rs1 ? x_early
                        : byp_m_rs1 ? m_final
                        : byp_w_rs1 ? wdata_W
                        : rf_rs1;
    wire [31:0] rs2_byp = (rs2 == 5'd0) ? 32'd0
                        : byp_x_rs2 ? x_early
                        : byp_m_rs2 ? m_final
                        : byp_w_rs2 ? wdata_W
                        : rf_rs2;

    // D needs a result that X does not have yet: memory data, or a mul/div that is still running
    wire x_rd_used = ((d_rs1_en && (rd_X == rs1) && (rs1 != 5'd0)) ||
                      (d_rs2_en && (rd_X == rs2) && (rs2 != 5'd0)));
    wire load_use = val_X && wen_X && x_rd_used &&
                    (x_no_byp || (md_X && !md_resp_val));
    // D needs memory data that has not arrived in M. stall_M alone does not hold D back: after a
    // load_use stall X is empty, and an empty X does not pass the stall on.
    wire m_rd_used = ((d_rs1_en && (rd_M == rs1) && (rs1 != 5'd0)) ||
                      (d_rs2_en && (rd_M == rs2) && (rs2 != 5'd0)));
    wire m_use_hazard = val_M && wen_M && mem_M && !dmem_resp_fire && m_rd_used;

    // jal redirects from D, once. A misaligned target (bit 1 set; bit 0 is always 0) traps in X
    // instead.
    assign tgt_D = pc_D + imm_D;
    assign exec_tgt_D_fw = (tgt_D < 32'h0000_4000) || (tgt_D[31:28] == 4'h4);
    wire d_jal_mis = d_jal && tgt_D[1];
    assign redirect_D_pulse = val_D && d_legal && d_jal && !d_jal_mis &&
                              !redirected_D && !squash_D && !irq_hold;

    // A mul/div request is sent as the instruction moves from D to X; D waits while the unit is
    // busy. It is never cancelled: a mul/div cannot trap, and X kills only younger instructions.
    wire d_md_op = val_D && d_legal && d_md;
    wire md_req_rdy_sel;
    wire md_req_val = d_md_op && !squash_D && !stall_X && !load_use &&
                      !m_use_hazard && !irq_hold && !i4_stall;
    wire md_req_fire = md_req_val && md_req_rdy_sel;

    // D stalls
    assign stall_D = val_D && (irq_hold || i4_stall || stall_X || load_use ||
                               m_use_hazard ||
                               (d_md_op && !md_req_rdy_sel));
    wire d_advance = val_D && !stall_D && !squash_D;

    always @(posedge clk) begin
        if (rst) begin
            val_X <= 1'b0;
            pc_X <= 32'd0; inst_X <= 32'd0;
            op0_X <= 32'd0; op1_X <= 32'd0; sdata_X <= 32'd0; imm_X <= 32'd0;
            alu_fn_X <= 4'd0; br_X <= BR_NONE;
            jalr_X <= 1'b0; link_X <= 1'b0; load_X <= 1'b0; store_X <= 1'b0;
            wen_X <= 1'b0; rd_X <= 5'd0; lsize_X <= 2'd0; lsign_X <= 1'b0;
            md_X <= 1'b0; md_isdiv_X <= 1'b0;
            poison_X <= 1'b0; illegal_X <= 1'b0; ecall_X <= 1'b0;
            ebreak_X <= 1'b0; mret_X <= 1'b0; jalmis_X <= 1'b0;
            csr_X <= 1'b0; csr_wen_X <= 1'b0;
            csr_op_X <= 2'b00; csr_wdata_X <= 32'd0;
            amo_X <= 1'b0; lr_X <= 1'b0; sc_X <= 1'b0; a_funct5_X <= 5'd0;
            b_X <= 1'b0; b_fn_X <= 5'd0;
            redirected_X <= 1'b0;
        end else if (!stall_X) begin
            val_X   <= d_advance;
            redirected_X <= 1'b0;
            if (d_advance) begin
                poison_X  <= poison_D;
                illegal_X <= !poison_D && !d_legal;
                ecall_X   <= d_legal && d_ecall;
                ebreak_X  <= d_legal && d_ebreak;
                mret_X    <= d_legal && d_mret;
                jalmis_X  <= d_legal && d_jal_mis;
                csr_X     <= d_legal && d_csr;
                csr_op_X  <= d_csr_op;
                csr_wen_X <= d_csr_wen;
                csr_wdata_X <= d_csr_imm ? imm_D : rs1_byp;
                pc_X    <= pc_D;
                inst_X  <= inst_D;
                op0_X   <= (d_op0_sel == OP0_PC) ? pc_D
                         : (d_op0_sel == OP0_Z)  ? 32'd0 : rs1_byp;
                op1_X   <= (d_op1_sel == OP1_RS2) ? rs2_byp : imm_D;
                sdata_X <= rs2_byp;
                imm_X   <= imm_D;
                alu_fn_X <= d_alu_fn;
                br_X    <= d_legal ? d_br : BR_NONE;
                jalr_X  <= d_legal && d_jalr;
                link_X  <= d_legal && d_link;
                load_X  <= d_legal && d_load;
                store_X <= d_legal && d_store;
                wen_X   <= d_legal && d_wen_eff;
                rd_X    <= rd;
                lsize_X <= d_lsize;
                lsign_X <= d_lsign;
                md_X    <= md_req_fire;
                md_isdiv_X <= d_md_isdiv;
                amo_X   <= d_legal && d_amo;
                lr_X    <= d_legal && d_lr;
                sc_X    <= d_legal && d_sc;
                a_funct5_X <= d_a_funct5;
                b_X     <= d_legal && d_b;
                b_fn_X  <= d_b_fn;
            end
        end else if (redirect_X_pulse) begin
            redirected_X <= 1'b1;   // stays in X: redirect only once
        end
    end

    wire alu_eq, alu_lt, alu_ltu;
    alu u_alu (.in0(op0_X), .in1(op1_X), .fn(alu_fn_X),
               .out(alu_out_X), .eq(alu_eq), .lt(alu_lt), .ltu(alu_ltu));
    bext u_bext (.in0(op0_X), .in1(op1_X), .fn(b_fn_X), .lt(alu_lt), .ltu(alu_ltu),
                 .out(b_out_X));

    // branches (the operands are rs1 and rs2)
    reg br_taken;
    always @(*) begin
        case (br_X)
            BR_EQ:  br_taken = alu_eq;
            BR_NE:  br_taken = !alu_eq;
            BR_LT:  br_taken = alu_lt;
            BR_GE:  br_taken = !alu_lt;
            BR_LTU: br_taken = alu_ltu;
            BR_GEU: br_taken = !alu_ltu;
            default: br_taken = 1'b0;
        endcase
    end

    // ------------------------------------------------- X: addresses and traps
    // Data accesses must fall in boot RAM, DDR3 or the device page. Timing: the ALU's 32-bit
    // address comes too late to check, so the check starts from rs1. Adding a sign-extended
    // 12-bit immediate changes the upper 20 bits by -1, 0 or +1, and the immediate's sign and the
    // carry out of the low 12 bits tell which. All three cases are checked in parallel and the
    // right one is picked. Any new instruction that uses this check must therefore be addressed
    // by rs1 + imm12, as loads, stores and jalr are, or by rs1 alone, as atomics are.
    wire        s_imm    = op1_X[31];
    wire [12:0] lo_sum13 = {1'b0, op0_X[11:0]} + {1'b0, op1_X[11:0]};
    wire        c12      = lo_sum13[12];
    wire [1:0]  add_lo2  = op0_X[1:0] + op1_X[1:0];

    wire [31:0] btgt = pc_X + imm_X;
    wire [31:0] jump_tgt = jalr_X ? (alu_out_X & 32'hFFFF_FFFE)
                                  : btgt;
    // bit 1 of the jump target, also without the adder (in a branch, bit 0 never carries)
    wire btgt1 = pc_X[1] ^ imm_X[1] ^ (pc_X[0] & imm_X[0]);
    wire x_tgt_mis = (br_taken || jalr_X) && (jalr_X ? lo_sum13[1] : btgt1);

    // lr traps as a load (causes 4 and 5), sc and AMOs as stores (6 and 7)
    wire x_a_any   = lr_X || sc_X || amo_X;
    wire x_ld_cls  = load_X || lr_X;
    wire x_mem_op  = val_X && (load_X || store_X || x_a_any);
    // alignment
    wire [1:0] daddr_lo2 = x_a_any ? op0_X[1:0] : add_lo2;
    wire x_mem_mis = x_mem_op && ((lsize_X == 2'd1 && daddr_lo2[0]) ||
                                  (lsize_X == 2'd2 && daddr_lo2 != 2'b00));
    // the range checks: 0 = upper bits unchanged, P = plus one, M = minus one
    wire [19:0] hi = op0_X[31:12];
    wire boot0 =  hi <= 20'h00003;
    wire ddr0  =  hi[19:16] == 4'h4;
    wire per0  =  hi == 20'hF0000;
    wire bootP = (hi >= 20'hFFFFF) || (hi <= 20'h00002);
    wire ddrP  = (hi >= 20'h3FFFF) && (hi <= 20'h4FFFE);
    wire perP  =  hi == 20'hEFFFF;
    wire bootM = (hi >= 20'h00001) && (hi <= 20'h00004);
    wire ddrM  = (hi >= 20'h40001) && (hi <= 20'h50000);
    wire perM  =  hi == 20'hF0001;
    wire sel_p1 = !x_a_any && !s_imm &&  c12;
    wire sel_m1 = !x_a_any &&  s_imm && !c12;
    wire boot_c = sel_p1 ? bootP : sel_m1 ? bootM : boot0;
    wire ddr_c  = sel_p1 ? ddrP  : sel_m1 ? ddrM  : ddr0;
    wire per_c  = sel_p1 ? perP  : sel_m1 ? perM  : per0;
    // atomics may not use the device page
    wire x_daddr_ok = boot_c || ddr_c || (per_c && !x_a_any);
    wire x_mem_fault = x_mem_mis || (x_mem_op && !x_daddr_ok);

    // a CSR that does not exist, or a write to a read-only one, is an illegal instruction
    wire csr_exists, csr_ro;
    wire x_csr_illegal = csr_X && (!csr_exists || (csr_ro && csr_wen_X));

    wire x_trap = val_X && (poison_X || illegal_X || x_csr_illegal ||
                            ebreak_X || ecall_X || jalmis_X || x_tgt_mis ||
                            x_mem_fault);
    reg [31:0] x_trap_cause;
    always @(*) begin
        if (poison_X)                     x_trap_cause = 32'd1;
        else if (illegal_X||x_csr_illegal) x_trap_cause = 32'd2;
        else if (ebreak_X)                x_trap_cause = 32'd3;
        else if (ecall_X)                 x_trap_cause = 32'd11;
        else if (jalmis_X || x_tgt_mis)   x_trap_cause = 32'd0;
        else if (x_mem_mis)               x_trap_cause = x_ld_cls ? 32'd4 : 32'd6;
        else                              x_trap_cause = x_ld_cls ? 32'd5 : 32'd7;
    end
    // a trap, like an mret, waits until M is free
    wire x_trap_take = x_trap && !stall_M;
    wire x_mret_take = val_X && mret_X && !x_trap && !stall_M;

    // An interrupt is taken when D has been held until everything older is done. Nothing that has
    // started is ever cancelled: a memory request or a mul/div runs to its end first. If an older
    // instruction traps or turns interrupts off, irq_hold falls and the interrupt waits.
    assign irq_take = irq_hold && val_D && !val_X && !val_M && !val_W;

    wire [31:0] csr_mtvec_base, csr_mepc_out;
    assign tgt_X = (x_trap_take || irq_take) ? csr_mtvec_base
                 : x_mret_take ? csr_mepc_out
                 : jump_tgt;
    // the range check for each target (see the fetch unit); devices are not executable
    wire exec_mtvec = (csr_mtvec_base < 32'h0000_4000) ||
                      (csr_mtvec_base[31:28] == 4'h4);
    wire exec_mepc  = (csr_mepc_out < 32'h0000_4000) ||
                      (csr_mepc_out[31:28] == 4'h4);
    wire exec_btgt  = (btgt < 32'h0000_4000) || (btgt[31:28] == 4'h4);
    wire exec_jalr  = boot_c || ddr_c;
    assign exec_tgt_X_fw = (x_trap_take || irq_take) ? exec_mtvec
                         : x_mret_take ? exec_mepc
                         : jalr_X ? exec_jalr : exec_btgt;
    // The only trap a branch or jalr can take is the misaligned target. Testing x_tgt_mis instead
    // of x_trap keeps the rest of the trap logic out of this path.
    assign redirect_X_pulse =
        (val_X && (br_taken || jalr_X) && !x_tgt_mis && !redirected_X) ||
        x_trap_take || x_mret_take || irq_take;
    assign squash_D = redirect_X_pulse;

    // ---------------------------------------------------- LR/SC reservation
    // The core's half. An lr arms a reservation on its 16-byte line, replacing any earlier one.
    // The hart's own sc, its own store or AMO to any address, or an mret clears it: the mret because
    // an interrupt may have come between an lr and its sc, and then the sc must fail. An sc without
    // a reservation on its line fails here: rd = 1, and nothing goes to memory. The D-cache has the
    // other half, which other harts' writes clear.
    reg         res_armed_r;
    reg  [31:4] res_line_r;
    wire sc_core_ok = sc_X && res_armed_r && (res_line_r == op0_X[31:4]);
    wire sc_corefail = sc_X && !sc_core_ok;
    assign sc_corefail_fw = val_X && sc_corefail && !x_trap;

    // dmem request, unless the instruction traps or is an sc that fails here
    wire x_is_mem = x_mem_op && !x_mem_fault && !poison_X && !illegal_X &&
                    !sc_corefail;
    assign dmem_req_val  = x_is_mem && !stall_M;   // M must be free for the response
    assign dmem_req_op   = amo_X ? {1'b1, a_funct5_X}
                         : lr_X  ? 6'h02
                         : sc_X  ? 6'h03
                         : store_X ? 6'h01 : 6'h00;
    assign dmem_req_addr = {alu_out_X[31:2], 2'b00};
    assign dmem_req_periph = per_c;

    always @(posedge clk) begin
        if (rst) begin
            res_armed_r <= 1'b0;
            res_line_r  <= 28'd0;
        end else if (x_advance && !x_trap) begin
            if (lr_X) begin
                res_armed_r <= 1'b1;
                res_line_r  <= op0_X[31:4];
            end else if (sc_X || store_X || amo_X) begin
                res_armed_r <= 1'b0;
            end else if (mret_X) begin
                res_armed_r <= 1'b0;
            end
        end
    end
    // store data goes on every lane; the strobes pick the bytes
    reg [31:0] st_data;
    reg [3:0]  st_strb;
    always @(*) begin
        case (lsize_X)
            2'd0: begin
                st_data = {4{sdata_X[7:0]}};
                st_strb = 4'b0001 << alu_out_X[1:0];
            end
            2'd1: begin
                st_data = {2{sdata_X[15:0]}};
                st_strb = alu_out_X[1] ? 4'b1100 : 4'b0011;
            end
            default: begin
                st_data = sdata_X;
                st_strb = 4'b1111;
            end
        endcase
    end
    assign dmem_req_wdata = (sc_X || amo_X) ? sdata_X : st_data;
    assign dmem_req_wstrb = store_X ? st_strb
                          : (sc_X || amo_X) ? 4'b1111 : 4'b0000;
    wire dmem_req_fire = dmem_req_val && dmem_req_rdy;

    // mul/div units: the request comes from D, the result is taken in X
    wire mul_req_rdy, div_req_rdy;
    wire mul_resp_val, div_resp_val;
    wire [31:0] mul_resp_result, div_resp_result;
    assign md_req_rdy_sel = d_md_isdiv ? div_req_rdy : mul_req_rdy;
    assign md_resp_val    = md_isdiv_X ? div_resp_val : mul_resp_val;
    assign md_resp_result = md_isdiv_X ? div_resp_result : mul_resp_result;
    wire md_resp_take = val_X && md_X && md_resp_val && !stall_M;

    mul_iter u_mul (
        .clk(clk), .rst(rst),
        .req_val(md_req_val && !d_md_isdiv), .req_rdy(mul_req_rdy),
        .req_fn(inst_D[13:12]), .req_a(rs1_byp), .req_b(rs2_byp),
        .resp_val(mul_resp_val), .resp_rdy(md_resp_take && !md_isdiv_X),
        .resp_result(mul_resp_result)
    );
    div_rest u_div (
        .clk(clk), .rst(rst),
        .req_val(md_req_val && d_md_isdiv), .req_rdy(div_req_rdy),
        .req_fn(inst_D[13:12]), .req_a(rs1_byp), .req_b(rs2_byp),
        .resp_val(div_resp_val), .resp_rdy(md_resp_take && md_isdiv_X),
        .resp_result(div_resp_result)
    );

    // X waits for dmem to accept its request, for a mul/div result, or for M. An instruction that
    // traps waits only for M.
    assign stall_X = val_X && ( x_trap ? stall_M
                              : ((x_is_mem && !dmem_req_fire) ||
                                 (md_X && !md_resp_val) || stall_M) );
    wire x_advance = val_X && !stall_X;

    // ------------------------------------------------------ CSR file
    // the write happens once, as the instruction leaves X; rd gets the value from before it
    wire csr_commit_w = csr_X && csr_wen_X && !x_trap && x_advance;

    csr_file #(.HART_ID(HART_ID)) u_csr (
        .clk(clk), .rst(rst), .timer_irq(timer_irq),
        .soft_irq(soft_irq), .ext_irq(ext_irq),
        .addr(inst_X[31:20]),
        .op(csr_op_X),
        .wen(csr_commit_w),
        .wdata(csr_wdata_X),
        .rdata(csr_rdata_fw),
        .exists(csr_exists),
        .ro(csr_ro),
        .tick_cycle(1'b1),
        .tick_instret(commit_val),
        .trap_en(x_trap_take || irq_take),
        .trap_pc(irq_take ? pc_D[31:2] : pc_X[31:2]),
        .trap_cause(irq_take ? csr_irq_cause : x_trap_cause),
        .mret_en(x_mret_take),
        .mtvec_base(csr_mtvec_base),
        .mepc_out(csr_mepc_out),
        .mie_out(csr_mie_out), .irq_elig(csr_irq_elig),
        .irq_cause(csr_irq_cause)
    );

    // ---------------------------------------------------------------- M stage
    always @(posedge clk) begin
        if (rst) begin
            val_M <= 1'b0;
            pc_M <= 32'd0; inst_M <= 32'd0;
            wen_M <= 1'b0; load_M <= 1'b0; store_M <= 1'b0;
            a_word_M <= 1'b0; sc_M <= 1'b0;
            rd_M <= 5'd0; result_M <= 32'd0;
            laddr_M <= 2'd0; lsize_M <= 2'd0; lsign_M <= 1'b0;
        end else if (!stall_M) begin
            // an instruction that traps ends here
            val_M <= x_advance && !x_trap;
            if (x_advance) begin
                pc_M     <= pc_X;
                inst_M   <= inst_X;
                wen_M    <= wen_X;
                load_M   <= load_X;
                store_M  <= store_X;
                a_word_M <= lr_X || amo_X;
                sc_M     <= sc_X && !sc_corefail;
                rd_M     <= rd_X;
                result_M <= sc_corefail_fw ? 32'd1
                          : csr_X ? csr_rdata_fw
                          : md_X ? md_resp_result
                          : link_X ? link_X_val
                          : b_X ? b_out_X : alu_out_X;
                laddr_M  <= alu_out_X[1:0];
                lsize_M  <= lsize_X;
                lsign_M  <= lsign_X;
            end
        end
    end

    // load data: pick the bytes and extend
    wire mem_M = load_M || store_M || a_word_M || sc_M;
    assign dmem_resp_rdy = val_M && mem_M;
    wire dmem_resp_fire = dmem_resp_val && dmem_resp_rdy;
    reg [31:0] lext;
    always @(*) begin
        case (lsize_M)
            2'd0: begin : byte_ext
                reg [7:0] b;
                case (laddr_M)
                    2'd0: b = dmem_resp_data[7:0];
                    2'd1: b = dmem_resp_data[15:8];
                    2'd2: b = dmem_resp_data[23:16];
                    default: b = dmem_resp_data[31:24];
                endcase
                lext = {{24{lsign_M & b[7]}}, b};
            end
            2'd1: begin : half_ext
                reg [15:0] h;
                h = laddr_M[1] ? dmem_resp_data[31:16] : dmem_resp_data[15:0];
                lext = {{16{lsign_M & h[15]}}, h};
            end
            default: lext = dmem_resp_data;
        endcase
    end
    // sc returns 0 for success and 1 for failure; lr and AMOs return the old word
    assign m_final = sc_M ? {31'd0, dmem_resp_sc_fail}
                   : (load_M || a_word_M) ? lext : result_M;

    // M waits for its memory response
    assign stall_M = val_M && mem_M && !dmem_resp_fire;
    wire m_advance = val_M && !stall_M;

    // ---------------------------------------------------------------- W stage
    always @(posedge clk) begin
        if (rst) begin
            val_W <= 1'b0;
            pc_W <= 32'd0; inst_W <= 32'd0; wdata_W <= 32'd0;
            wen_W <= 1'b0; rd_W <= 5'd0;
        end else begin
            val_W <= m_advance;
            if (m_advance) begin
                pc_W    <= pc_M;
                inst_W  <= inst_M;
                wen_W   <= wen_M;
                rd_W    <= rd_M;
                wdata_W <= m_final;
            end
        end
    end

    regfile u_rf (
        .clk(clk),
        .wen(val_W && wen_W), .waddr(rd_W), .wdata(wdata_W),
        .raddr0(rs1), .rdata0(rf_rs1),
        .raddr1(rs2), .rdata1(rf_rs2)
    );

    // commit trace: W never stalls, so every valid W is one completed instruction
    assign commit_val   = val_W;
    assign commit_pc    = pc_W;
    assign commit_inst  = inst_W;
    assign commit_wen   = wen_W;
    assign commit_waddr = rd_W;
    assign commit_wdata = wdata_W;

endmodule
