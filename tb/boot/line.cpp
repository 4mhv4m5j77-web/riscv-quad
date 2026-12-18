// Drive serial input, sample serial output and observe the first DDR instruction on each core.
#ifdef SINGLE
#include "Vsoc_single.h"
using Chip = Vsoc_single;
#else
#include "Vsoc_mcore.h"
#include "Vsoc_mcore___024root.h"
using Chip = Vsoc_mcore;
#endif
#include "clock.h"
#include <array>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

class Board {
    Chip chip;
    Clocks clocks{CORE_HALF, UI_HALF, 1};
    int bit = -1, wait = 0, byte = 0;
    uint64_t cycle = 0;
    int exit_code = -1;
    std::array<uint32_t, 4> pc{}, inst{};
    std::vector<unsigned> output;
    std::vector<uint8_t> image;
    uint32_t base = 0;
    bool launch_allowed = false;
    unsigned requests = 0, cleared = 0, polled = 0, workers = 0;
    unsigned worker_begin = 0, worker_end = 0, app_clears = 0;

    uint32_t word(size_t at) const {
        uint32_t w = 0;
        for (unsigned i = 0; i < 4; ++i) w |= uint32_t(image.at(at + i)) << (8 * i);
        return w;
    }

    void tick() {
        clocks.tick(chip);
        ++cycle;
        if (chip.rst) return;
        if (chip.sim_exit_val) exit_code = chip.sim_exit_code;
#ifndef SINGLE
        if (chip.psvc_val && chip.psvc_addr >= 0x304 && chip.psvc_addr <= 0x30c && !pc[0]) {
            unsigned h = (chip.psvc_addr - 0x300) / 4;
            unsigned mask = 1 << h;
            if (chip.psvc_we && !chip.psvc_hart && chip.psvc_data == 1) {
                if (requests & mask) throw std::runtime_error("FAIL duplicate launch request");
                requests |= mask;
            }
            if (chip.psvc_we && chip.psvc_hart == h && !chip.psvc_data) {
                if (!(requests & mask) || (cleared & mask))
                    throw std::runtime_error("FAIL stray start reply");
                cleared |= mask;
            }
            if (!chip.psvc_we && !chip.psvc_hart && !chip.psvc_data && (cleared & mask)) polled |= mask;
        }
        if (pc[0] && chip.psvc_val && chip.psvc_we && chip.psvc_hart && !chip.psvc_data &&
            chip.psvc_addr == 0x300 + 4 * chip.psvc_hart) app_clears |= 1 << chip.psvc_hart;
        if (chip.sim_exit_val && pc[0] && app_clears != 14)
            throw std::runtime_error("FAIL program exited before all workers cleared their requests");
        for (unsigned hart = 0; hart < 4; ++hart) {
            auto addr = chip.commit_pc[hart];
            if (!(chip.commit_val & (1 << hart)) || addr < 0x40000000) continue;
            if (addr >= worker_begin && addr < worker_end) workers |= 1 << hart;
            else workers &= ~(1 << hart);
            if (!launch_allowed) throw std::runtime_error("FAIL core left boot RAM before launch");
            if (!hart && (requests != 14 || cleared != 14 || polled != 14))
                throw std::runtime_error("FAIL loader left before all three replies");
            if (!image.empty() && (addr < base || addr % 4 || word(20ull + addr - base) !=
                                   chip.commit_inst[hart])) {
                std::cerr << "core " << hart << " retired unexpected code at " << std::hex << addr << "\n";
                throw std::runtime_error("instruction differs from serial image");
            }
            if (!pc[hart]) {
                pc[hart] = addr;
                inst[hart] = chip.commit_inst[hart];
            }
        }
#endif
        if (bit < 0) {
            if (!chip.uart_tx) {
                bit = 0;
                wait = UART_DIV + UART_DIV / 2;
                byte = 0;
            }
        } else if (--wait == 0) {
            if (bit == 8) {
                if (!chip.uart_tx) throw std::runtime_error("bad UART stop bit");
                output.push_back(byte);
                bit = -1;
            } else {
                byte |= chip.uart_tx << bit++;
                wait = UART_DIV;
            }
        }
    }
public:
    Board() {
        chip.clk = 0;
        chip.ui_clk_ext = 0;
        chip.rst = 1;
        chip.uart_rx = 1;
        chip.eval();
        reset();
    }
    void run(unsigned n) { while (n--) tick(); }
    void reset() {
        chip.rst = 1;
        run(12);
        chip.rst = 0;
        bit = -1;
        launch_allowed = false;
        requests = cleared = polled = app_clears = workers = 0;
        pc.fill(0);
        inst.fill(0);
        exit_code = -1;
        output.clear();
    }
    // This file is a read-only comparison. Only uart_rx can deliver program bytes to the chip.
    void watch(const std::string &path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) throw std::runtime_error("cannot open expected image");
        image.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        base = word(8);
        if (word(4) + 20ull != image.size()) throw std::runtime_error("incorrect image size");
    }
#ifndef SINGLE
    void post(const std::string &args) {
        unsigned addr;
        uint64_t before, after;
        if (!(std::istringstream(args) >> addr >> before >> after))
            throw std::runtime_error("expected load time address and header times");
        // Boot RAM is cached. Observe both stores, even though the high word should be zero.
        uint32_t lo = 0, hi = 0;
        bool low = false, high = false;
        uint64_t start = cycle, last = cycle, gap = 0;
        while (!low || !high) {
            tick();
            gap = std::max(gap, cycle - last);
            if (chip.psvc_val && !chip.psvc_we && !chip.psvc_hart && chip.psvc_addr == 4)
                last = cycle;
            for (unsigned b = 0; b < 4; ++b) {
                if (!(chip.svc_val & (1 << b)) || ((chip.svc_hart >> (2*b)) & 3) ||
                    ((chip.svc_op >> (6*b)) & 63) != 1) continue;
                if (chip.svc_addr[b] == addr) { lo = chip.svc_data[b]; low = true; }
                if (chip.svc_addr[b] == addr + 4) { hi = chip.svc_data[b]; high = true; }
            }
            if (cycle - start > LOADER_HZ) throw std::runtime_error("FAIL missing load time");
        }
        uint64_t elapsed = (uint64_t(hi) << 32) | lo;
        std::cerr << "POST observed for " << cycle - start << " cycles, longest UART status gap "
                  << gap << ", load time " << elapsed << " cycles\n";
        if (cycle - start <= LOADER_HZ / 100 || gap > LOADER_HZ / 100)
            throw std::runtime_error("FAIL expected UART reads every 10 ms during a long POST");
        // The last overflow poll precedes verification. Header acceptance precedes its ACK.
        if (elapsed < last - after || elapsed > cycle - before)
            throw std::runtime_error("FAIL load time outside header and POST bounds");
    }
    void retained_image() {
        std::ifstream in("build/retained.bin", std::ios::binary);
        if (!in) throw std::runtime_error("missing boot test program");
        auto &ram = chip.rootp->soc_mcore__DOT__u_bootram__DOT__mem;
        size_t i = 0;
        for (char byte; in.get(byte); ++i) {
            if (i >= 16384) throw std::runtime_error("boot image too large");
            auto &word = ram[i / 16][i / 4 % 4];
            unsigned shift = 8 * (i % 4);
            word = (word & ~(255u << shift)) | (uint32_t(uint8_t(byte)) << shift);
        }
        reset();
    }
    void marks(unsigned addr) {
        const auto &ram = chip.rootp->soc_mcore__DOT__g_ddrreal__DOT__u_ddr3__DOT__mem;
        for (unsigned h = 1; h < 4; ++h) {
            unsigned off = addr - 0x40000000 + 4 * (1 + h);
            if (off / 16 >= std::size(ram.m_storage) || ram[off / 16][(off / 4) % 4] != 1)
                throw std::runtime_error("FAIL old done mark missing in backing DDR");
        }
    }
    void watch_worker(const std::string &range) {
        size_t split = range.find(' ');
        worker_begin = std::stoul(range.substr(0, split), nullptr, 16);
        worker_end = worker_begin + std::stoul(range.substr(split + 1), nullptr, 16);
    }
    void until(const std::string &event) {
        for (unsigned i = 0; i < 3 * LOADER_HZ; ++i) {
            tick();
            if (event == "banner" && bit >= 1 && output.empty()) return;
            if (event == "launch" && requests) return;
            if (event == "running" && workers == 15 && exit_code < 0) return;
        }
        throw std::runtime_error("FAIL reset point never reached: " + event);
    }
    void allow_launch() { launch_allowed = true; }
    void check_memory() const {
        // At VERIFIED, instruction fetches must see every sent byte in backing DDR.
        const auto &ram = chip.rootp->soc_mcore__DOT__g_ddrreal__DOT__u_ddr3__DOT__mem;
        if (image.size() <= 20 || base < 0x40000000) throw std::runtime_error("missing DDR image");
        for (size_t i = 20; i < image.size(); ++i) {
            size_t offset = uint64_t(base) - 0x40000000 + i - 20;
            if (offset / 16 >= std::size(ram.m_storage))
                throw std::runtime_error("image outside simulated DDR");
            uint32_t word = ram[offset/16][(offset/4)%4];
            uint8_t byte = word >> (8 * (offset%4));
            if (byte != image[i]) {
                std::cerr << "DDR byte mismatch at " << std::hex << base+i-20 << ": read "
                          << unsigned(byte) << ", expected " << unsigned(image[i]) << "\n";
                throw std::runtime_error("verified image differs from backing DDR");
            }
        }
    }
#endif
    void send(unsigned value) {
        for (int b = 0; b < 10; ++b) {
            chip.uart_rx = ((0x200 | (value << 1)) >> b) & 1;
            run(UART_DIV);
        }
    }
    void reply() {
        std::printf("%llu %u %d", (unsigned long long)cycle, LOADER_HZ, exit_code);
        for (unsigned i = 0; i < 4; ++i) std::printf(" %08x/%08x", pc[i], inst[i]);
        std::printf(" ");
        for (auto c : output) std::printf("%02x", c);
        std::puts("");
        std::fflush(stdout);
        output.clear();
    }
};

int main() {
    Board board;
    for (std::string cmd; std::getline(std::cin, cmd);) {
        if (cmd == "reset") board.reset();
#ifndef SINGLE
        else if (cmd == "allow-launch") board.allow_launch();
        else if (cmd.compare(0, 7, "worker ") == 0)
            board.watch_worker(cmd.substr(7));
        else if (cmd == "retained") board.retained_image();
        else if (cmd.compare(0, 5, "post ") == 0) board.post(cmd.substr(5));
        else if (cmd.compare(0, 6, "marks ") == 0) board.marks(std::stoul(cmd.substr(6), nullptr, 16));
        else if (cmd.compare(0, 6, "until ") == 0) board.until(cmd.substr(6));
        else if (cmd == "check-memory") board.check_memory();
#endif
        else if (cmd.compare(0, 6, "watch ") == 0) board.watch(cmd.substr(6));
        else if (cmd.at(0) == 'r') board.run(std::stoul(cmd.substr(1)));
        else if (cmd.at(0) == 'w' && cmd.size() % 2 == 1) {
            for (size_t i = 1; i < cmd.size(); i += 2) board.send(std::stoul(cmd.substr(i, 2), nullptr, 16));
        } else return 2;
        board.reply();
    }
}
