// Advance two square waves to each successive rising edge of the core clock.
#pragma once
#include <algorithm>
#include <cstdint>

class Clocks {
    uint64_t core, ui;
    unsigned core_half, ui_half;
public:
    Clocks(unsigned c, unsigned u, unsigned phase) : core(c), ui(u + phase), core_half(c), ui_half(u) {}
    template<class Chip> void tick(Chip &chip) {
        do {
            auto next = std::min(core, ui);
            bool core_edge = next == core;
            if (core_edge) {
                core += core_half;
                chip.clk ^= 1;
            }
            if (next == ui) {
                ui += ui_half;
                chip.ui_clk_ext ^= 1;
            }
            chip.eval();
            if (core_edge && chip.clk) return;
        } while (true);
    }
};
