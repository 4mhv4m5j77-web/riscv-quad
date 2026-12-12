// Cache network with controllable backpressure at the bank response queues.
module cachenet_tb (
    input wire [3:0] block_inject,
    input  wire         clk,
    input  wire         rst,

    // core-side: 4 requesters (flattened, requester r at bit r / slice [r*W +: W])
    input  wire [3:0]   core_req_val,
    output wire [3:0]   core_req_rdy,
    input  wire [23:0]  core_req_op,      // 4 x [5:0]
    input  wire [127:0] core_req_addr,    // 4 x [31:0]
    input  wire [127:0] core_req_wdata,   // 4 x [31:0]
    input  wire [15:0]  core_req_wstrb,   // 4 x [3:0]
    input  wire [7:0]   core_req_hart,    // 4 x [1:0]
    output wire [3:0]   core_resp_val,
    input  wire [3:0]   core_resp_rdy,
    output wire [127:0] core_resp_rdata,  // 4 x [31:0]
    output wire [3:0]   core_resp_scfail,

    // bank-side: 4 banks (the cache core-side interface, one per bank)
    output wire [3:0]   bank_req_val,
    input  wire [3:0]   bank_req_rdy,
    output wire [23:0]  bank_req_op,
    output wire [127:0] bank_req_addr,
    output wire [127:0] bank_req_wdata,
    output wire [15:0]  bank_req_wstrb,
    output wire [7:0]   bank_req_hart,
    input  wire [3:0]   bank_resp_val,
    output wire [3:0]   bank_resp_rdy,
    input  wire [127:0] bank_resp_rdata,
    input  wire [3:0]   bank_resp_scfail
);
    cachenet dut (
        .clk(clk),
        .rst(rst),
        .core_req_val(core_req_val),
        .core_req_rdy(core_req_rdy),
        .core_req_op(core_req_op),
        .core_req_addr(core_req_addr),
        .core_req_wdata(core_req_wdata),
        .core_req_wstrb(core_req_wstrb),
        .core_req_hart(core_req_hart),
        .core_resp_val(core_resp_val),
        .core_resp_rdy(core_resp_rdy),
        .core_resp_rdata(core_resp_rdata),
        .core_resp_scfail(core_resp_scfail),
        .bank_req_val(bank_req_val),
        .bank_req_rdy(bank_req_rdy),
        .bank_req_op(bank_req_op),
        .bank_req_addr(bank_req_addr),
        .bank_req_wdata(bank_req_wdata),
        .bank_req_wstrb(bank_req_wstrb),
        .bank_req_hart(bank_req_hart),
        .bank_resp_val(bank_resp_val),
        .bank_resp_rdy(bank_resp_rdy),
        .bank_resp_rdata(bank_resp_rdata),
        .bank_resp_scfail(bank_resp_scfail)
    );
    always @* begin
        if (block_inject[0]) force dut.u_respring.g_node[0].u_r.u_iq_t.full = 1'b1;
        else release dut.u_respring.g_node[0].u_r.u_iq_t.full;
    end
    always @* begin
        if (block_inject[1]) force dut.u_respring.g_node[1].u_r.u_iq_t.full = 1'b1;
        else release dut.u_respring.g_node[1].u_r.u_iq_t.full;
    end
    always @* begin
        if (block_inject[2]) force dut.u_respring.g_node[2].u_r.u_iq_t.full = 1'b1;
        else release dut.u_respring.g_node[2].u_r.u_iq_t.full;
    end
    always @* begin
        if (block_inject[3]) force dut.u_respring.g_node[3].u_r.u_iq_t.full = 1'b1;
        else release dut.u_respring.g_node[3].u_r.u_iq_t.full;
    end
endmodule
