`timescale 1 ns / 1 ps
// mem_arbiter2 - merges two memory requesters and sends each request to boot RAM or DDR3.
//
// Port 0 is the I-cache side, port 1 the D-cache side. Every transfer is a 16-byte line. Addresses
// 0x4xxx_xxxx go to DDR3 and all others to the boot RAM; the cores have already refused unmapped
// addresses, so there is no error response.
//
// One request is in progress at a time: the next is accepted only after the response has been
// taken. Every request gets one response, writes too (their data means nothing). When both ports
// are waiting, the one not served last goes first.
//
// A requester must hold its request until it is accepted. Once a request has been offered to a
// memory, the choice is locked until it is accepted, so it never changes while it waits.
module mem_arbiter2 (
    input  wire         clk,
    input  wire         rst,
    // DDR3 is ready; once high it stays high until reset. While it is low, requests for DDR3 are
    // left waiting, so that one of them cannot block the other port's boot RAM requests.
    input  wire         calib_ok,

    // port 0: I-cache side
    input  wire         req0_val,
    output wire         req0_rdy,
    input  wire         req0_we,
    input  wire [31:4]  req0_addr,
    input  wire [127:0] req0_wline,
    output wire         resp0_val,
    input  wire         resp0_rdy,
    output wire [127:0] resp0_rline,

    // port 1: D-cache side
    input  wire         req1_val,
    output wire         req1_rdy,
    input  wire         req1_we,
    input  wire [31:4]  req1_addr,
    input  wire [127:0] req1_wline,
    output wire         resp1_val,
    input  wire         resp1_rdy,
    output wire [127:0] resp1_rline,

    // boot RAM
    output wire         boot_req_val,
    input  wire         boot_req_rdy,
    output wire         boot_req_we,
    output wire [31:4]  boot_req_addr,
    output wire [127:0] boot_req_wline,
    input  wire         boot_resp_val,
    output wire         boot_resp_rdy,
    input  wire [127:0] boot_resp_rline,

    // DDR3
    output wire         ddr3_req_val,
    input  wire         ddr3_req_rdy,
    output wire         ddr3_req_we,
    output wire [31:4]  ddr3_req_addr,
    output wire [127:0] ddr3_req_wline,
    input  wire         ddr3_resp_val,
    output wire         ddr3_resp_rdy,
    input  wire [127:0] ddr3_resp_rline
);
    // ------------------------------------------------------------- state
    reg busy_r;      // a request is accepted and its response not yet taken
    reg gnt_r;       // its port, or the port of a locked request
    reg lock_r;      // a request is offered but not yet accepted
    reg sel_ddr3_r;  // the request in progress went to DDR3
    reg last_r;      // the port served last

    // ----------------------------------------------------- grant
    wire elig0 = req0_val && (calib_ok || (req0_addr[31:28] != 4'h4));
    wire elig1 = req1_val && (calib_ok || (req1_addr[31:28] != 4'h4));
    wire pick = last_r ? (elig0 ? 1'b0 : 1'b1)
                       : (elig1 ? 1'b1 : 1'b0);
    wire gnt  = lock_r ? gnt_r : pick;

    // ------------------------------------------------------------ requests
    // A locked request was allowed when it was locked; don't ask again.
    wire         m_val   = lock_r ? (gnt ? req1_val : req0_val)
                                  : (gnt ? elig1    : elig0);
    wire         m_we    = gnt ? req1_we    : req0_we;
    wire [31:4]  m_addr  = gnt ? req1_addr  : req0_addr;
    wire [127:0] m_wline = gnt ? req1_wline : req0_wline;
    wire         m_ddr3  = (m_addr[31:28] == 4'h4);

    wire req_phase = !busy_r && m_val;
    assign boot_req_val = req_phase && !m_ddr3;
    assign ddr3_req_val = req_phase &&  m_ddr3;
    assign boot_req_we    = m_we;
    assign boot_req_addr  = m_addr;
    assign boot_req_wline = m_wline;
    assign ddr3_req_we    = m_we;
    assign ddr3_req_addr  = m_addr;
    assign ddr3_req_wline = m_wline;

    wire d_rdy    = m_ddr3 ? ddr3_req_rdy : boot_req_rdy;
    wire req_fire = req_phase && d_rdy;
    assign req0_rdy = req_phase && !gnt && d_rdy;
    assign req1_rdy = req_phase &&  gnt && d_rdy;

    // ----------------------------------------------------------- responses
    wire         r_val  = sel_ddr3_r ? ddr3_resp_val   : boot_resp_val;
    wire [127:0] r_line = sel_ddr3_r ? ddr3_resp_rline : boot_resp_rline;
    assign resp0_val   = busy_r && !gnt_r && r_val;
    assign resp1_val   = busy_r &&  gnt_r && r_val;
    assign resp0_rline = r_line;
    assign resp1_rline = r_line;

    wire u_rdy = gnt_r ? resp1_rdy : resp0_rdy;
    assign boot_resp_rdy = busy_r && !sel_ddr3_r && u_rdy;
    assign ddr3_resp_rdy = busy_r &&  sel_ddr3_r && u_rdy;
    wire resp_fire = busy_r && r_val && u_rdy;

    // ------------------------------------------------------------- control
    always @(posedge clk) begin
        if (rst) begin
            busy_r     <= 1'b0;
            gnt_r      <= 1'b0;
            lock_r     <= 1'b0;
            sel_ddr3_r <= 1'b0;
            last_r     <= 1'b1;              // port 0 goes first after reset
        end else begin
            if (req_fire) begin
                busy_r     <= 1'b1;
                lock_r     <= 1'b0;
                gnt_r      <= gnt;
                sel_ddr3_r <= m_ddr3;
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
endmodule
