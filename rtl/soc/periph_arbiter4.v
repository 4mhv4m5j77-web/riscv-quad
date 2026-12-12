`timescale 1 ns / 1 ps
// periph_arbiter4 - merges the four cores' peripheral requests onto one port, round-robin.
//
// Each core has a slot that holds one waiting request, and reqN_rdy just says that slot N is
// empty. That costs a cycle per request, but otherwise each core's ready would depend on the other
// cores' requests in the same cycle, and that path is long.
//
// One request is in progress at a time, and only the core that made it gets the response. Every
// request gets one response, writes too (their data means nothing). A slot empties when the port
// accepts its request; the core still waits for the response before it sends another.
//
// Once a request has been offered at the port, the choice is locked until it is accepted, so it
// never changes while it waits.
//
// addr is the byte offset in the peripheral page, 0xF000_0000. we = 1 exactly when wstrb is not
// zero.
module periph_arbiter4 (
    input  wire        clk,
    input  wire        rst,

    // from the cores
    input  wire        req0_val,
    output wire        req0_rdy,
    input  wire        req0_we,
    input  wire [11:0] req0_addr,
    input  wire [31:0] req0_wdata,
    input  wire [3:0]  req0_wstrb,
    output wire        resp0_val,
    input  wire        resp0_rdy,
    output wire [31:0] resp0_rdata,

    input  wire        req1_val,
    output wire        req1_rdy,
    input  wire        req1_we,
    input  wire [11:0] req1_addr,
    input  wire [31:0] req1_wdata,
    input  wire [3:0]  req1_wstrb,
    output wire        resp1_val,
    input  wire        resp1_rdy,
    output wire [31:0] resp1_rdata,

    input  wire        req2_val,
    output wire        req2_rdy,
    input  wire        req2_we,
    input  wire [11:0] req2_addr,
    input  wire [31:0] req2_wdata,
    input  wire [3:0]  req2_wstrb,
    output wire        resp2_val,
    input  wire        resp2_rdy,
    output wire [31:0] resp2_rdata,

    input  wire        req3_val,
    output wire        req3_rdy,
    input  wire        req3_we,
    input  wire [11:0] req3_addr,
    input  wire [31:0] req3_wdata,
    input  wire [3:0]  req3_wstrb,
    output wire        resp3_val,
    input  wire        resp3_rdy,
    output wire [31:0] resp3_rdata,

    // the shared port
    output wire        p_req_val,
    input  wire        p_req_rdy,
    output wire        p_req_we,
    output wire [11:0] p_req_addr,
    output wire [31:0] p_req_wdata,
    output wire [3:0]  p_req_wstrb,
    input  wire        p_resp_val,
    output wire        p_resp_rdy,
    input  wire [31:0] p_resp_rdata,

    // For the simulation tests; nothing in the chip uses it. One pulse per request, in the cycle
    // after its response is taken. svc_data is the word written or the word read.
    output wire        svc_val,
    output wire [1:0]  svc_hart,
    output wire        svc_we,
    output wire [11:0] svc_addr,
    output wire [31:0] svc_data
);
    // ------------------------------------------------------------- state
    reg       busy_r;   // a request is accepted and its response not yet taken
    reg [1:0] gnt_r;    // its core, or the core of a locked request
    reg       lock_r;   // a request is offered but not yet accepted
    reg [1:0] last_r;   // the core served last

    // one waiting request per core
    reg        slot0_val_r,   slot1_val_r,   slot2_val_r,   slot3_val_r;
    reg        slot0_we_r,    slot1_we_r,    slot2_we_r,    slot3_we_r;
    reg [11:0] slot0_addr_r,  slot1_addr_r,  slot2_addr_r,  slot3_addr_r;
    reg [31:0] slot0_wdata_r, slot1_wdata_r, slot2_wdata_r, slot3_wdata_r;
    reg [3:0]  slot0_wstrb_r, slot1_wstrb_r, slot2_wstrb_r, slot3_wstrb_r;

    // ----------------------------------------------------- grant
    // Look at the cores in order, starting after the one served last. rot[k] means that the k-th
    // of them has a request. The fourth is picked when those three have none, and m_val says if it
    // has one.
    wire [3:0] vals = {slot3_val_r, slot2_val_r, slot1_val_r, slot0_val_r};
    wire [1:0] ptr  = last_r + 2'd1;
    reg  [2:0] rot;
    always @(*) begin
        case (ptr)
            2'd0:    rot = vals[2:0];
            2'd1:    rot = vals[3:1];
            2'd2:    rot = {vals[0], vals[3:2]};
            default: rot = {vals[1:0], vals[3]};
        endcase
    end
    wire [1:0] off  = rot[0] ? 2'd0 :
                      rot[1] ? 2'd1 :
                      rot[2] ? 2'd2 : 2'd3;
    wire [1:0] pick = ptr + off;
    wire [1:0] gnt  = lock_r ? gnt_r : pick;

    // ------------------------------------------------------------ requests
    reg         m_val;
    reg         m_we;
    reg  [11:0] m_addr;
    reg  [31:0] m_wdata;
    reg  [3:0]  m_wstrb;
    always @(*) begin
        case (gnt)
            2'd0: begin
                m_val   = slot0_val_r;
                m_we    = slot0_we_r;
                m_addr  = slot0_addr_r;
                m_wdata = slot0_wdata_r;
                m_wstrb = slot0_wstrb_r;
            end
            2'd1: begin
                m_val   = slot1_val_r;
                m_we    = slot1_we_r;
                m_addr  = slot1_addr_r;
                m_wdata = slot1_wdata_r;
                m_wstrb = slot1_wstrb_r;
            end
            2'd2: begin
                m_val   = slot2_val_r;
                m_we    = slot2_we_r;
                m_addr  = slot2_addr_r;
                m_wdata = slot2_wdata_r;
                m_wstrb = slot2_wstrb_r;
            end
            default: begin
                m_val   = slot3_val_r;
                m_we    = slot3_we_r;
                m_addr  = slot3_addr_r;
                m_wdata = slot3_wdata_r;
                m_wstrb = slot3_wstrb_r;
            end
        endcase
    end

    wire req_phase = !busy_r && m_val;
    assign p_req_val   = req_phase;
    assign p_req_we    = m_we;
    assign p_req_addr  = m_addr;
    assign p_req_wdata = m_wdata;
    assign p_req_wstrb = m_wstrb;

    wire req_fire = req_phase && p_req_rdy;
    assign req0_rdy = !slot0_val_r;
    assign req1_rdy = !slot1_val_r;
    assign req2_rdy = !slot2_val_r;
    assign req3_rdy = !slot3_val_r;

    // fill an empty slot; empty a full one when its request is accepted at the port
    always @(posedge clk) begin
        if (rst) begin
            slot0_val_r <= 1'b0;
            slot1_val_r <= 1'b0;
            slot2_val_r <= 1'b0;
            slot3_val_r <= 1'b0;
        end else begin
            if (slot0_val_r) begin
                if (req_fire && (gnt == 2'd0)) slot0_val_r <= 1'b0;
            end else if (req0_val) begin
                slot0_val_r   <= 1'b1;
                slot0_we_r    <= req0_we;
                slot0_addr_r  <= req0_addr;
                slot0_wdata_r <= req0_wdata;
                slot0_wstrb_r <= req0_wstrb;
            end
            if (slot1_val_r) begin
                if (req_fire && (gnt == 2'd1)) slot1_val_r <= 1'b0;
            end else if (req1_val) begin
                slot1_val_r   <= 1'b1;
                slot1_we_r    <= req1_we;
                slot1_addr_r  <= req1_addr;
                slot1_wdata_r <= req1_wdata;
                slot1_wstrb_r <= req1_wstrb;
            end
            if (slot2_val_r) begin
                if (req_fire && (gnt == 2'd2)) slot2_val_r <= 1'b0;
            end else if (req2_val) begin
                slot2_val_r   <= 1'b1;
                slot2_we_r    <= req2_we;
                slot2_addr_r  <= req2_addr;
                slot2_wdata_r <= req2_wdata;
                slot2_wstrb_r <= req2_wstrb;
            end
            if (slot3_val_r) begin
                if (req_fire && (gnt == 2'd3)) slot3_val_r <= 1'b0;
            end else if (req3_val) begin
                slot3_val_r   <= 1'b1;
                slot3_we_r    <= req3_we;
                slot3_addr_r  <= req3_addr;
                slot3_wdata_r <= req3_wdata;
                slot3_wstrb_r <= req3_wstrb;
            end
        end
    end

    // ----------------------------------------------------------- responses
    assign resp0_val   = busy_r && (gnt_r == 2'd0) && p_resp_val;
    assign resp1_val   = busy_r && (gnt_r == 2'd1) && p_resp_val;
    assign resp2_val   = busy_r && (gnt_r == 2'd2) && p_resp_val;
    assign resp3_val   = busy_r && (gnt_r == 2'd3) && p_resp_val;
    assign resp0_rdata = p_resp_rdata;
    assign resp1_rdata = p_resp_rdata;
    assign resp2_rdata = p_resp_rdata;
    assign resp3_rdata = p_resp_rdata;

    reg u_rdy;
    always @(*) begin
        case (gnt_r)
            2'd0:    u_rdy = resp0_rdy;
            2'd1:    u_rdy = resp1_rdy;
            2'd2:    u_rdy = resp2_rdy;
            default: u_rdy = resp3_rdy;
        endcase
    end
    assign p_resp_rdy = busy_r && u_rdy;
    wire resp_fire = busy_r && p_resp_val && u_rdy;

    // ------------------------------------------------------------- control
    always @(posedge clk) begin
        if (rst) begin
            busy_r <= 1'b0;
            gnt_r  <= 2'd0;
            lock_r <= 1'b0;
            last_r <= 2'd3;                  // core 0 goes first after reset
        end else begin
            if (req_fire) begin
                busy_r <= 1'b1;
                lock_r <= 1'b0;
                gnt_r  <= gnt;
            end else if (req_phase) begin
                lock_r <= 1'b1;
                gnt_r  <= gnt;
            end
            if (resp_fire) begin
                busy_r <= 1'b0;
                last_r <= gnt_r;
            end
        end
    end

    // ----------------------------------------------- simulation test port
    reg        svc_val_r;
    reg [1:0]  svc_hart_r;
    reg        svc_we_r;
    reg [11:0] svc_addr_r;
    reg [31:0] svc_wdata_r;
    reg [31:0] svc_data_r;
    always @(posedge clk) begin
        if (rst) begin
            svc_val_r <= 1'b0;
        end else begin
            svc_val_r <= resp_fire;
            if (req_fire) begin
                svc_hart_r  <= gnt;
                svc_we_r    <= m_we;
                svc_addr_r  <= m_addr;
                svc_wdata_r <= m_wdata;
            end
            if (resp_fire)
                svc_data_r <= svc_we_r ? svc_wdata_r : p_resp_rdata;
        end
    end
    assign svc_val  = svc_val_r;
    assign svc_hart = svc_hart_r;
    assign svc_we   = svc_we_r;
    assign svc_addr = svc_addr_r;
    assign svc_data = svc_data_r;
endmodule
