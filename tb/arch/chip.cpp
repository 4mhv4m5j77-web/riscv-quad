// Run a linked architecture test on soc_single and print the words its signature loop loads.
#include "Vsoc_single.h"
#include "Vsoc_single___024root.h"
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <stdexcept>

int main(int argc, char **argv) {
    if (argc != 6) return 2;
    const unsigned entry = std::stoul(argv[2], nullptr, 16);
    const unsigned reader = std::stoul(argv[3], nullptr, 16);
    const unsigned tohost = std::stoul(argv[4], nullptr, 16);
    const unsigned words = std::stoul(argv[5]);
    if (entry != 0x40000000 || !words) return 2;
    Vsoc_single top;
    top.clk = 0;
    top.rst = 1;
    top.uart_rx = 1;
    top.eval();
    auto &boot = top.rootp->soc_single__DOT__u_bootram__DOT__mem;
    boot[0][0] = 0x400002b7;  // lui t0,0x40000
    boot[0][1] = 0x00028067;  // jr t0
    auto &ram = top.rootp->soc_single__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem;
    std::ifstream binary(argv[1], std::ios::binary);
    if (!binary) return 2;
    size_t bytes = 0;
    char c;
    while (binary.get(c)) {
        if (bytes / 16 >= sizeof(ram) / sizeof(ram[0])) throw std::runtime_error("program exceeds DDR");
        auto &word = ram[bytes / 16][bytes / 4 % 4];
        if (bytes % 4 == 0) word = 0;
        word |= uint32_t(uint8_t(c)) << (8 * (bytes % 4));
        ++bytes;
    }
    bool halted = false;
    unsigned seen = 0;
    for (unsigned i = 0; i < 10000000; i++) {
        top.rst = i < 8;
        top.clk = 1;
        top.eval();
        top.clk = 0;
        top.eval();
        if (top.svc_val && top.svc_addr == tohost && top.svc_op == 1) {
            if (top.svc_data != 1) throw std::runtime_error("tohost failure");
            halted = true;
        }
        if (top.commit_val && top.commit_pc == reader) {
            if (!halted || !top.commit_wen || top.commit_waddr != 7)
                throw std::runtime_error("invalid signature load");
            std::printf("%08x\n", top.commit_wdata);
            ++seen;
        }
        if (top.sim_exit_val) return halted && seen == words && top.sim_exit_code == 0 ? 0 : 1;
    }
    std::fprintf(stderr, "timeout after %u signature words\n", seen);
    return 1;
}
