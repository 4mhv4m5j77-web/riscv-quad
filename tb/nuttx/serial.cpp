// Each request clocks the SoC and optionally watches a half-open PC range.
// Reply with UART byte count and the mask of harts retiring in that range.
#include "Vsoc_mcore.h"
#include "Vsoc_mcore___024root.h"
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    VerilatedContext context;
    context.threads(1);
    Vsoc_mcore soc(&context);
    soc.clk = soc.ui_clk_ext = 0;
    soc.rst = soc.uart_rx = 1;
    soc.eval();
    auto &ram = soc.rootp->soc_mcore__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem;
    for (auto &line : ram.m_storage)
        for (auto &word : line.m_storage) word = 0xa5a5a5a5;
    FILE *image = argc == 3 ? fopen(argv[1], "rb") : nullptr;
    if (!image) return 1;
    for (auto &line : ram.m_storage) {
        if (fread(&line[0], 1, 16, image) < 16) break;
    }
    if (ferror(image) || fgetc(image) != EOF) return 1;
    fclose(image);
    auto &boot = soc.rootp->soc_mcore__DOT__u_bootram__DOT__mem;
    boot[0][0] = 0x400002b7;  // lui t0,0x40000
    boot[0][1] = 0x00028067;  // jr t0

    int late = std::stoi(argv[2]);
    if (late >= 0 && late < 4) {
        boot[0][0] = 0xf1402573;              // csrr a0,mhartid
        boot[0][1] = 0x00000313 | late << 20; // li t1,late
        boot[0][2] = 0x00651863;              // bne a0,t1,+16
        boot[0][3] = 0x00200337;              // lui t1,0x200 (2^21 iterations)
        boot[1][0] = 0xfff30313;              // addi t1,t1,-1
        boot[1][1] = 0xfe031ee3;              // bnez t1,-4
        boot[1][2] = 0x400002b7;              // lui t0,0x40000
        boot[1][3] = 0x00028067;              // jr t0
    }

    constexpr unsigned div = UART_DIV;
    std::cout << 10 * div << '\n' << std::flush;
    uint64_t clock = 0, sample = 0;
    int bit = -1;
    unsigned char byte = 0;
    bool prev = true;
    unsigned clocks, size, lo, hi;
    while (std::cin >> clocks >> size >> lo >> hi && std::cin.get() == '\n') {
        std::vector<unsigned char> input(size);
        if (!std::cin.read(reinterpret_cast<char *>(input.data()), size) ||
            size * 10 * div > clocks) return 1;
        std::string output;
        unsigned mask = 0;
        for (unsigned i = 0; i < clocks; ++i, ++clock) {
            unsigned frame = i / (10 * div);
            unsigned frame_bit = i / div % 10;
            soc.uart_rx = frame >= size || ((0x200 | input[frame] << 1) >> frame_bit & 1);
            soc.rst = clock < 8;
            soc.clk = 0; soc.eval();
            if (hi)
                for (int h = 0; h < 4; ++h)
                    if ((soc.commit_val >> h & 1) && lo <= soc.commit_pc[h] && soc.commit_pc[h] < hi)
                        mask |= 1u << h;
            soc.clk = 1; soc.eval();
            bool pin = soc.uart_tx;
            if (bit < 0 && prev && !pin) {
                bit = byte = 0;
                sample = clock + div / 2;
            }
            prev = pin;
            if (bit >= 0 && clock == sample) {
                if ((bit == 0 && pin) || (bit == 9 && !pin)) {
                    std::cerr << "bad UART " << (bit ? "stop" : "start") << " bit\n";
                    return 1;
                }
                if (bit > 0 && bit < 9) byte |= pin << (bit - 1);
                if (bit == 9) output += byte;
                bit = bit == 9 ? -1 : bit + 1;
                sample += div;
            }
        }
        std::cout << output.size() << ' ' << mask << '\n' << output << std::flush;
    }
}
