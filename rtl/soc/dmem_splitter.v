`timescale 1 ns / 1 ps
// dmem_splitter - sends a core's data requests to the D-cache or to the peripherals.
//
// The 4 KiB page at 0xF000_0000 is peripherals; everything else is cached memory. Purely
// combinational.
//
// Bad addresses and atomics on peripherals never get here: the core traps them instead of sending
// a request. So there is no error response, and the peripheral side has no op.
//
// The core has one request outstanding at a time, so at most one side has a response.
module dmem_splitter (
    // from the core
    input  wire        core_req_val,
    output wire        core_req_rdy,
    input  wire        core_req_we,
    input  wire [5:0]  core_req_op,
    input  wire [31:0] core_req_addr,
    input  wire        core_req_periph,
    input  wire [31:0] core_req_wdata,
    input  wire [3:0]  core_req_wstrb,
    output wire        core_resp_val,
    input  wire        core_resp_rdy,
    output wire [31:0] core_resp_rdata,

    // to the D-cache, which decodes op and ignores we
    output wire        cache_req_val,
    input  wire        cache_req_rdy,
    output wire        cache_req_we,
    output wire [5:0]  cache_req_op,
    output wire [31:0] cache_req_addr,
    output wire [31:0] cache_req_wdata,
    output wire [3:0]  cache_req_wstrb,
    input  wire        cache_resp_val,
    output wire        cache_resp_rdy,
    input  wire [31:0] cache_resp_rdata,

    // to the peripherals: plain reads and writes; we = 1 exactly when wstrb is not zero
    output wire        periph_req_val,
    input  wire        periph_req_rdy,
    output wire        periph_req_we,
    output wire [11:0] periph_req_addr,
    output wire [31:0] periph_req_wdata,
    output wire [3:0]  periph_req_wstrb,
    input  wire        periph_resp_val,
    output wire        periph_resp_rdy,
    input  wire [31:0] periph_resp_rdata
);
    // The core computes core_req_periph alongside the address: whenever core_req_val is high, it
    // equals (core_req_addr[31:12] == 20'hF0000). Decoding the address here instead would put the
    // core's 32-bit address adder in the path to core_req_rdy, which feeds the core's stall logic.
    wire is_periph = core_req_periph;

    // -------------------------------------------------------- requests
    assign cache_req_val   = core_req_val && !is_periph;
    assign cache_req_we    = core_req_we;
    assign cache_req_op    = core_req_op;
    assign cache_req_addr  = core_req_addr;
    assign cache_req_wdata = core_req_wdata;
    assign cache_req_wstrb = core_req_wstrb;

    assign periph_req_val   = core_req_val && is_periph;
    assign periph_req_we    = core_req_we;
    assign periph_req_addr  = core_req_addr[11:0];
    assign periph_req_wdata = core_req_wdata;
    assign periph_req_wstrb = core_req_wstrb;

    assign core_req_rdy = is_periph ? periph_req_rdy : cache_req_rdy;

    // ------------------------------------------------------- responses
    assign core_resp_val   = cache_resp_val || periph_resp_val;
    assign core_resp_rdata = cache_resp_val ? cache_resp_rdata
                                            : periph_resp_rdata;
    assign cache_resp_rdy  = core_resp_rdy;
    assign periph_resp_rdy = core_resp_rdy && !cache_resp_val;
endmodule
