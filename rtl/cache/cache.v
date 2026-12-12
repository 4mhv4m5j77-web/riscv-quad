`timescale 1 ns / 1 ps
// cache - a blocking cache (one request at a time): write-back, write-allocate, 16-byte lines,
// two ways with LRU replacement or direct-mapped. The four-core chip has eight of them: an
// I-cache for each core, and four banks that together are the D-cache all cores share. Address
// bits [5:4] select the bank; a bank leaves them out of its index and tag, because they never
// differ within it.
//
// States:
//   I           idle
//   TC          tag check. A read hit is answered here.
//   RD, WD      read and write the data arrays
//   EP, ER, EW  evict a dirty line: read it, send it to memory, wait for the acknowledgment
//   RR, RW, RU  refill: ask memory for the line, wait for it, write it to the arrays
//   W           hold the response until the core takes it
//
// Cycles for a hit, counting both the one that accepts the request and the one with the response:
// READ 2, WRITE, LR and a successful SC 4, AMO 5. An SC that fails takes 3.
//
// Core port: val/rdy. A request is accepted when idle, or in the cycle the response to the last
// one is taken, so req_rdy depends on resp_rdy. req_op is 0=READ 1=WRITE 2=LR 3=SC,
// {1,funct5}=AMO with the funct5 of the instruction. Everything works on one word; addr[1:0] is
// ignored. wstrb selects the bytes of a WRITE. The response is the word read (READ, LR), the old
// word (AMO) or sc_fail (SC).
//
// Memory port: val/rdy, one request outstanding, whole lines. Every request gets one response, a
// write too, but a write's response data is ignored.
//
// The arrays are synchronous RAMs: what is read in one cycle was addressed in the cycle before.
// So in every cycle that may accept a request, the arrays get the address on the core port, and
// TC already has the tags and data of the new request. The RAM output that follows a write is
// never used; after a refill the data comes from the refill buffer.
//
// Atomics: an AMO reads and writes its word in one request, and nothing comes in between because
// the cache is blocking. For LR/SC the cache keeps one reservation per hart, the line of its last
// LR. It is cleared by another hart's write to that line (WRITE, AMO or successful SC) and by any
// SC of its own, but not by the hart's own writes: core.v watches for those. An SC without a
// reservation on its line fails and writes nothing. Evicting the line does not clear it.
//
// svc_*, for simulation, shows in which order the cache did its operations. svc_val is high for
// one cycle per request, the first in which the response is valid. svc_data is the word read
// (READ, LR), the word as it now is in the cache (WRITE, AMO, successful SC) or 0 (failed SC).
module cache #(
    parameter P_CAPACITY  = 4096,  // bytes; a power of two, at least 2 sets
    parameter P_ASSOC     = 2,     // ways: 1 or 2
    parameter P_NUM_BANKS = 0,     // 4 = this is one of four banks; 0 = it is not
    // which bank this is; only the simulation check at the end of the file uses it
    parameter P_BANK_ID   = 0
) (
    input  wire        clk,
    input  wire        rst,

    // core port
    input  wire        req_val,
    output wire        req_rdy,
    input  wire [5:0]  req_op,
    input  wire [31:0] req_addr,
    input  wire [31:0] req_wdata,
    input  wire [3:0]  req_wstrb,   // WRITE only
    input  wire [1:0]  req_hart,
    output wire        resp_val,
    input  wire        resp_rdy,
    output wire [31:0] resp_rdata,
    output wire        resp_sc_fail,

    // memory port
    output wire         mem_req_val,
    input  wire         mem_req_rdy,
    output wire         mem_req_we,
    output wire [31:4]  mem_req_addr,   // line address
    output wire [127:0] mem_req_wline,
    input  wire         mem_resp_val,
    output wire         mem_resp_rdy,
    input  wire [127:0] mem_resp_rline,

    // for simulation, see above
    output wire        svc_val,
    output wire [1:0]  svc_hart,
    output wire [5:0]  svc_op,
    output wire [31:0] svc_addr,
    output wire [31:0] svc_data,
    output wire        svc_sc_success
);
    // ---------------------------------------------------------- geometry
    function integer clog2;
        input integer value;
        integer v;
        begin
            v = value - 1;
            for (clog2 = 0; v > 0; clog2 = clog2 + 1) v = v >> 1;
        end
    endfunction

    localparam NUM_SETS = P_CAPACITY / 16 / P_ASSOC;
    localparam IDX_W    = clog2(NUM_SETS);
    localparam IDX_LO   = (P_NUM_BANKS != 0) ? 6 : 4;  // a bank skips [5:4]
    localparam TAG_W    = 32 - IDX_LO - IDX_W;

    // ------------------------------------------------------- op encoding
    localparam [5:0] OP_READ  = 6'h00, OP_WRITE = 6'h01,
                     OP_LR    = 6'h02, OP_SC    = 6'h03;
    // the funct5 of each AMO
    localparam [4:0] A_ADD  = 5'b00000, A_SWAP = 5'b00001, A_XOR = 5'b00100,
                     A_OR   = 5'b01000, A_AND  = 5'b01100, A_MIN = 5'b10000,
                     A_MAX  = 5'b10100, A_MINU = 5'b11000, A_MAXU = 5'b11100;

    function [31:0] amo_alu;   // the new memory word
        input [4:0]  fn;
        input [31:0] old;
        input [31:0] rs2;
        case (fn)
            A_ADD:   amo_alu = old + rs2;
            A_SWAP:  amo_alu = rs2;
            A_XOR:   amo_alu = old ^ rs2;
            A_OR:    amo_alu = old | rs2;
            A_AND:   amo_alu = old & rs2;
            A_MIN:   amo_alu = ($signed(old) < $signed(rs2)) ? old : rs2;
            A_MAX:   amo_alu = ($signed(old) < $signed(rs2)) ? rs2 : old;
            A_MINU:  amo_alu = (old < rs2) ? old : rs2;
            A_MAXU:  amo_alu = (old < rs2) ? rs2 : old;
            // never reached: core.v lets only these nine through
            default: amo_alu = rs2;
        endcase
    endfunction

    // ----------------------------------------------------------- the FSM
    localparam [3:0] S_I  = 4'd0,  S_TC = 4'd1,  S_RD = 4'd2,  S_WD = 4'd3,
                     S_EP = 4'd4,  S_ER = 4'd5,  S_EW = 4'd6,  S_RR = 4'd7,
                     S_RW = 4'd8,  S_RU = 4'd9,  S_W  = 4'd10;

    reg [3:0] state;

    // the current request
    reg [5:0]  q_op;
    reg [31:0] q_addr, q_wdata;
    reg [3:0]  q_wstrb;
    reg [1:0]  q_hart;

    wire q_is_write = (q_op == OP_WRITE);
    wire q_is_lr    = (q_op == OP_LR);
    wire q_is_sc    = (q_op == OP_SC);
    wire q_is_amo   = q_op[5];
    wire q_needs_rd = (q_op == OP_READ) || q_is_lr || q_is_amo;

    wire [IDX_W-1:0] q_idx  = q_addr[IDX_LO +: IDX_W];
    wire [TAG_W-1:0] q_tag  = q_addr[IDX_LO+IDX_W +: TAG_W];
    wire [1:0]       q_word = q_addr[3:2];
    wire [27:0]      q_line = q_addr[31:4];

    // transaction registers
    reg         use_way_r;              // the way being read, written or refilled
    reg [TAG_W-1:0] victim_tag_r;
    reg [127:0] ebuf_r;                 // the line being evicted
    reg [127:0] rbuf_r;                 // the line from memory
    reg         refill_r;               // it was a miss: read rbuf_r, not the arrays
    reg [31:0]  amo_res_r;
    reg [31:0]  resp_rdata_r;
    reg         resp_sc_fail_r;
    reg         svc_val_r;
    reg [31:0]  svc_data_r;
    reg         svc_scs_r;

    // ------------------------------------------------ tag + data arrays
    // Each way has one tag RAM and four data RAMs, one for each word of the line, all with the
    // same address, so a whole line is read or written at once. The address comes straight from
    // the core port in any state that may accept a request (see the top of the file).
    wire [TAG_W-1:0] tag_rd   [0:P_ASSOC-1];
    wire [127:0]     way_line [0:P_ASSOC-1];
    wire [P_ASSOC-1:0] way_hit, way_valid, way_dirty;
    wire hit     = |way_hit;
    wire hit_way = (P_ASSOC > 1) && way_hit[P_ASSOC-1];  // at most one way hits
    wire fast_ok = (state == S_TC) && (q_op == OP_READ) && hit;  // read hit
    wire [IDX_W-1:0] arr_addr = ((state == S_I) || (state == S_W) || fast_ok)
                              ? req_addr[IDX_LO +: IDX_W] : q_idx;
    wire fast_fire = fast_ok && resp_rdy;                 // and it is taken
    wire w_fire = (state == S_W) && resp_rdy;          // the response held in W is taken
    wire [31:0] fast_word = way_line[hit_way][32*q_word +: 32];

    // what WD writes
    wire [3:0]  wd_strb  = q_is_write ? q_wstrb : 4'hF;  // all others write the whole word
    wire [31:0] wd_wdata = q_is_amo ? amo_res_r : q_wdata;

    genvar gw, gl;
    generate
        for (gw = 0; gw < P_ASSOC; gw = gw + 1) begin : g_way
            localparam [0:0] LWAY = gw;

            cache_tag_ram #(.W(TAG_W), .DEPTH(NUM_SETS), .AW(IDX_W)) u_tag (
                .clk   (clk),
                .we    ((state == S_RU) && (use_way_r == LWAY)),
                .addr  (arr_addr),
                .wdata (q_tag),
                .rdata (tag_rd[gw])
            );

            // valid and dirty bits are flip-flops, not in the RAMs
            reg [NUM_SETS-1:0] valid_w, dirty_w;
            always @(posedge clk) begin
                if (rst) begin
                    valid_w <= {NUM_SETS{1'b0}};
                    dirty_w <= {NUM_SETS{1'b0}};
                end else if ((state == S_RU) && (use_way_r == LWAY)) begin
                    valid_w[q_idx] <= 1'b1;
                    dirty_w[q_idx] <= 1'b0;
                end else if ((state == S_WD) && (use_way_r == LWAY)) begin
                    dirty_w[q_idx] <= 1'b1;
                end
            end
            assign way_valid[gw] = valid_w[q_idx];
            assign way_dirty[gw] = dirty_w[q_idx];
            assign way_hit[gw]   = way_valid[gw] && (tag_rd[gw] == q_tag);

            for (gl = 0; gl < 4; gl = gl + 1) begin : g_lane
                localparam [1:0] LLANE = gl;
                wire [3:0] lane_we =
                    ((state == S_RU) && (use_way_r == LWAY)) ? 4'hF :
                    ((state == S_WD) && (use_way_r == LWAY)
                                     && (q_word == LLANE))   ? wd_strb :
                                                               4'h0;
                wire [31:0] lane_wd = (state == S_RU)
                                    ? rbuf_r[32*gl +: 32] : wd_wdata;
                cache_data_ram #(.DEPTH(NUM_SETS), .AW(IDX_W)) u_data (
                    .clk   (clk),
                    .we    (lane_we),
                    .addr  (arr_addr),
                    .wdata (lane_wd),
                    .rdata (way_line[gw][32*gl +: 32])
                );
            end
        end
    endgenerate

    // --------------------------------------------- victim selection
    // an invalid way first, else the least recently used
    wire lru_bit;
    wire victim_way = (P_ASSOC == 1) ? 1'b0
                    : (!way_valid[0] ? 1'b0
                    : (!way_valid[P_ASSOC-1] ? 1'b1 : lru_bit));
    wire victim_valid = way_valid[victim_way];
    wire victim_dirty = way_dirty[victim_way];

    generate
        if (P_ASSOC == 2) begin : g_lru
            reg [NUM_SETS-1:0] lru_r;   // for each set, the least recently used way
            always @(posedge clk) begin
                if (rst)
                    lru_r <= {NUM_SETS{1'b0}};
                else if (fast_ok)
                    lru_r[q_idx] <= ~hit_way;
                else if (((state == S_RD) && !q_is_amo) || (state == S_WD))
                    lru_r[q_idx] <= ~use_way_r;
            end
            assign lru_bit = lru_r[q_idx];
        end else begin : g_lru1
            assign lru_bit = 1'b0;
        end
    endgenerate

    // ------------------------------------------- LR/SC reservations
    reg  [3:0]    res_val_r;
    reg  [4*28-1:0] res_line_r;

    wire [3:0] res_match;                     // whose reservation is on this line
    generate
        for (gw = 0; gw < 4; gw = gw + 1) begin : g_res
            assign res_match[gw] = res_val_r[gw]
                                   && (res_line_r[28*gw +: 28] == q_line);
        end
    endgenerate

    wire       sc_ok        = res_match[q_hart];
    wire       sc_fail_now  = q_is_sc && !sc_ok;
    wire [3:0] hart_onehot  = 4'b0001 << q_hart;
    wire       inval_others = q_is_write || q_is_amo || (q_is_sc && sc_ok);
    wire [3:0] res_clr = (inval_others ? (res_match & ~hart_onehot) : 4'h0)
                       | (q_is_sc ? hart_onehot : 4'h0);
    wire [3:0] res_set = q_is_lr ? hart_onehot : 4'h0;

    always @(posedge clk) begin
        if (rst) begin
            res_val_r <= 4'h0;
        end else if (state == S_TC) begin
            res_val_r <= (res_val_r & ~res_clr) | res_set;
            if (q_is_lr)
                res_line_r[28*q_hart +: 28] <= q_line;
        end
    end

    // -------------------------------------------------- data-phase muxes
    wire [127:0] rd_line = refill_r ? rbuf_r : way_line[use_way_r];
    wire [31:0]  rd_word = rd_line[32*q_word +: 32];
    wire [31:0]  amo_result = amo_alu(q_op[4:0], rd_word, q_wdata);
    // the whole word after WD, for svc_data
    wire [31:0]  wd_new_word = {wd_strb[3] ? wd_wdata[31:24] : rd_word[31:24],
                                wd_strb[2] ? wd_wdata[23:16] : rd_word[23:16],
                                wd_strb[1] ? wd_wdata[15:8]  : rd_word[15:8],
                                wd_strb[0] ? wd_wdata[7:0]   : rd_word[7:0]};

    // ------------------------------------------- FSM
    always @(posedge clk) begin
        if (rst) begin
            state     <= S_I;
            refill_r  <= 1'b0;
            svc_val_r <= 1'b0;
        end else begin
            svc_val_r <= 1'b0;                    // one-cycle event pulse
            case (state)
                S_I: if (req_val) begin
                    q_op     <= req_op;
                    q_addr   <= req_addr;
                    q_wdata  <= req_wdata;
                    q_wstrb  <= req_wstrb;
                    q_hart   <= req_hart;
                    refill_r <= 1'b0;
                    state    <= S_TC;
                end
                S_TC: if (fast_ok) begin          // read hit
                    if (resp_rdy) begin           // response taken
                        if (req_val) begin        // accept the next request
                            q_op     <= req_op;
                            q_addr   <= req_addr;
                            q_wdata  <= req_wdata;
                            q_wstrb  <= req_wstrb;
                            q_hart   <= req_hart;
                            refill_r <= 1'b0;
                            state    <= S_TC;
                        end else
                            state    <= S_I;
                    end else begin                // response not taken: hold it in W
                        resp_rdata_r   <= fast_word;
                        resp_sc_fail_r <= 1'b0;
                        state          <= S_W;
                    end
                end else begin
                    use_way_r      <= hit ? hit_way : victim_way;
                    victim_tag_r   <= tag_rd[victim_way];
                    resp_rdata_r   <= {31'b0, sc_fail_now};
                    resp_sc_fail_r <= sc_fail_now;
                    if (sc_fail_now) begin        // a failed SC does nothing more
                        svc_val_r  <= 1'b1;
                        svc_data_r <= 32'h0;
                        svc_scs_r  <= 1'b0;
                        state      <= S_W;
                    end else if (hit)
                        state <= q_needs_rd ? S_RD : S_WD;
                    else if (victim_valid && victim_dirty)
                        state <= S_EP;
                    else
                        state <= S_RR;
                end
                S_RD: begin                       // read
                    resp_rdata_r <= rd_word;
                    amo_res_r    <= amo_result;
                    if (q_is_amo)
                        state <= S_WD;
                    else begin
                        svc_val_r  <= 1'b1;
                        svc_data_r <= rd_word;
                        svc_scs_r  <= 1'b0;
                        state      <= S_W;
                    end
                end
                S_WD: begin                       // write
                    svc_val_r  <= 1'b1;
                    svc_data_r <= wd_new_word;
                    svc_scs_r  <= q_is_sc;
                    state      <= S_W;
                end
                S_EP: begin                       // the line was addressed in TC
                    ebuf_r <= way_line[use_way_r];
                    state  <= S_ER;
                end
                S_ER: if (mem_req_rdy)  state <= S_EW;
                S_EW: if (mem_resp_val) state <= S_RR;   // write acknowledged
                S_RR: if (mem_req_rdy)  state <= S_RW;
                S_RW: if (mem_resp_val) begin
                    rbuf_r   <= mem_resp_rline;
                    refill_r <= 1'b1;
                    state    <= S_RU;
                end
                S_RU: state <= q_needs_rd ? S_RD : S_WD; // write the line to the arrays
                S_W: if (w_fire && req_val) begin        // response taken, next request accepted
                    q_op     <= req_op;
                    q_addr   <= req_addr;
                    q_wdata  <= req_wdata;
                    q_wstrb  <= req_wstrb;
                    q_hart   <= req_hart;
                    refill_r <= 1'b0;                     // never serve a stale rbuf_r
                    state    <= S_TC;
                end else if (resp_rdy)                    // response taken
                    state    <= S_I;
                default: state <= S_I;
            endcase
        end
    end

    // ------------------------------------------------------------- ports
    assign req_rdy      = (state == S_I) || fast_fire || w_fire;
    assign resp_val     = (state == S_W) || fast_ok;
    assign resp_rdata   = fast_ok ? fast_word : resp_rdata_r;
    assign resp_sc_fail = fast_ok ? 1'b0      : resp_sc_fail_r;

    wire [27:0] evict_line;
    generate
        if (P_NUM_BANKS != 0) begin : g_evb      // put the bank number back
            assign evict_line = {victim_tag_r, q_idx, q_addr[5:4]};
        end else begin : g_evu
            assign evict_line = {victim_tag_r, q_idx};
        end
    endgenerate

    assign mem_req_val   = (state == S_ER) || (state == S_RR);
    assign mem_req_we    = (state == S_ER);
    assign mem_req_addr  = (state == S_ER) ? evict_line : q_line;
    assign mem_req_wline = ebuf_r;
    assign mem_resp_rdy  = (state == S_EW) || (state == S_RW);

    assign svc_val        = svc_val_r || fast_ok;
    assign svc_hart       = q_hart;
    assign svc_op         = q_op;
    assign svc_addr       = q_addr;
    assign svc_data       = fast_ok ? fast_word : svc_data_r;
    assign svc_sc_success = fast_ok ? 1'b0 : svc_scs_r;

    // -------------------------------------------- bank check, simulation only
    // A bank must never accept an address that belongs to another bank. Define BANK_ID_ASSERT to
    // check it; P_BANK_ID must then be set on every bank.
`ifdef BANK_ID_ASSERT
    generate if (P_NUM_BANKS != 0) begin : g_bankchk
        always @(posedge clk)
            if (!rst && req_val && req_rdy
                     && (req_addr[5:4] != P_BANK_ID[1:0]))
                $fatal(1,
                    "cache bank-route violation: P_BANK_ID=%0d accepted addr=%08h (addr[5:4]=%0d)",
                    P_BANK_ID, req_addr, req_addr[5:4]);
    end endgenerate
`endif
endmodule
