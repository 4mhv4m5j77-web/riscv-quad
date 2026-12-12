// Leave a DDR request waiting on each port in turn while the other port reads boot RAM.
#include "Vmem_arbiter2.h"
#include <stdexcept>

int main() {
    Vmem_arbiter2 dut;
    auto tick = [&]() {
        dut.clk = 1;
        dut.eval();
        dut.clk = 0;
        dut.eval();
    };
    for (unsigned port = 0; port < 2; ++port) {
        dut.clk = 0;
        dut.rst = 1;
        dut.calib_ok = 0;
        dut.boot_req_rdy = dut.resp0_rdy = dut.resp1_rdy = 1;
        dut.ddr3_req_rdy = dut.boot_resp_val = dut.ddr3_resp_val = 0;
        dut.req0_val = dut.req1_val = 0;
        dut.eval();
        tick();
        dut.rst = 0;
        dut.req0_addr = port == 0 ? 0x4000000 : 1;
        dut.req1_addr = port == 1 ? 0x4000000 : 1;
        dut.req0_val = port == 0;
        dut.req1_val = port == 1;
        dut.eval();
        if (dut.ddr3_req_val || dut.req0_rdy || dut.req1_rdy)
            throw std::runtime_error("FAIL offered a DDR request before calibration");
        tick();
        dut.req0_val = dut.req1_val = 1;
        dut.eval();
        if (!dut.boot_req_val || dut.boot_req_addr != 1 ||
            dut.req0_rdy != (port == 1) || dut.req1_rdy != (port == 0))
            throw std::runtime_error("FAIL waiting DDR request blocked boot RAM");
        tick();
        dut.req0_val = port == 0;
        dut.req1_val = port == 1;
        dut.boot_resp_val = 1;
        dut.eval();
        tick();
        dut.boot_resp_val = 0;
        dut.calib_ok = dut.ddr3_req_rdy = 1;
        dut.eval();
        if (!dut.ddr3_req_val || dut.req0_rdy != (port == 0) || dut.req1_rdy != (port == 1))
            throw std::runtime_error("FAIL DDR request did not resume after calibration");
    }
}
