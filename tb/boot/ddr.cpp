// Run the assembly programs across two clocks and compare the shared cache and harts with the model.
#include "clock.h"
#include "../final_memory.h"
#include "../counter_reads.h"
#include "../device_reads.h"
#include "elf.h"
#include "hart.h"
#ifdef QUAD
#include "Vsoc_mcore.h"
#include "Vsoc_mcore___024root.h"
using Chip = Vsoc_mcore;
#else
#include "Vsoc_single.h"
#include "Vsoc_single___024root.h"
using Chip = Vsoc_single;
#endif
#include <iostream>
#include <array>
#include <deque>
#include <optional>
#include <stdexcept>

// The ELF files keep their initial DDR data in the first 256 KiB.
template<class Ram> void preload(Ram &ram, mcore::DirectMem &mem, uint32_t base, unsigned bytes) {
    for (unsigned i = 0; i < bytes; i += 4) {
        if (!mem.peek32(base + i, &ram[i/16][(i/4)%4]))
            throw std::runtime_error("ELF outside model memory");
    }
}

struct Service {
    uint32_t address, data;
    unsigned op;
    bool success;
};

void check_service(Service event, const mcore::StepObservation &obs, mcore::DirectMem &mem) {
    if (!obs.has_mem_op || obs.mem_op.addr >= mcore::kPeriphBase)
        throw std::runtime_error("cache served a different instruction from the model");
    unsigned op = 0;
    if ((obs.inst & 127) == 0x23) op = 1;
    if ((obs.inst & 127) == 0x2f) {
        unsigned funct = obs.inst >> 27;
        op = (funct == 2 || funct == 3) ? funct : 32 + funct;
    }
    unsigned address = obs.mem_op.addr & ~3u;
    uint32_t word = 0;
    bool failed_sc = op == 3 && !obs.mem_op.is_store;
    if (!failed_sc && !mem.peek32(address, &word)) throw std::runtime_error("unmapped cache access");
    if (event.op != op || event.address != address ||
        event.data != word || event.success != (op == 3 && obs.mem_op.is_store)) {
        std::cerr << std::hex << "cache address " << event.address << " op " << event.op
                  << " word " << event.data << ", expected " << address << " op " << op
                  << " word " << word << " at pc " << obs.pc << "\n";
        throw std::runtime_error("cache service mismatch");
    }
}

#ifdef QUAD
// Step shared-memory instructions when the banks serve them. Record their results until retirement.
class FourHarts {
    std::array<mcore::Hart, 4> cpus{mcore::Hart(0), mcore::Hart(1), mcore::Hart(2), mcore::Hart(3)};
    std::array<std::optional<mcore::StepObservation>, 4> pending;
    unsigned finished = 0;

    mcore::StepObservation step(unsigned h, mcore::DirectMem &mem) {
        if (!cpus[h].step(mem).retired) throw std::runtime_error("unexpected trap on the four-core chip");
        return cpus[h].last_observation();
    }
    mcore::StepObservation service(unsigned h, mcore::DirectMem &mem) {
        if (pending[h]) throw std::runtime_error("second service before retirement");
        pending[h] = step(h, mem);
        return *pending[h];
    }
    void commit(Chip &chip, unsigned h, mcore::DirectMem &mem) {
        auto obs = pending[h] ? *pending[h] : step(h, mem);
        if (obs.has_mem_op && !pending[h]) throw std::runtime_error("missing service before commit");
        pending[h].reset();
        if (chip.commit_pc[h] != obs.pc || chip.commit_inst[h] != obs.inst ||
            ((chip.commit_wen >> h) & 1u) != obs.rd_wen ||
            (obs.rd_wen && (((chip.commit_waddr >> (5*h)) & 31u) != obs.rd ||
                            chip.commit_wdata[h] != obs.wdata))) {
            std::cerr << "hart " << h << " pc " << std::hex << chip.commit_pc[h]
                      << " expected pc " << obs.pc << "\n";
            throw std::runtime_error("four-core chip retired a different instruction or result");
        }
        if (obs.has_mem_op && obs.mem_op.addr == mcore::kPeriphSimExit) {
            if (finished & (1u << h)) throw std::runtime_error("repeated exit");
            finished |= 1u << h;
        }
    }
public:
    FourHarts() { for (auto &cpu : cpus) cpu.reset(); }

    bool tick(Chip &chip, mcore::DirectMem &mem) {
        unsigned waiting = chip.commit_val;
        for (unsigned h = 0; h < 4; ++h) {
            if (!(waiting & (1u << h))) continue;
            unsigned op = chip.commit_inst[h] & 127;
            // A device store can retire on the same edge as its registered service pulse.
            if (!pending[h] && (op == 3 || op == 0x23 || op == 0x2f)) continue;
            commit(chip, h, mem);
            waiting &= ~(1u << h);
        }
        for (unsigned b = 0; b < 4; ++b) {
            if (!(chip.svc_val & (1u << b))) continue;
            unsigned hart = (chip.svc_hart >> (2*b)) & 3;
            Service event{chip.svc_addr[b], chip.svc_data[b], (chip.svc_op >> (6*b)) & 63,
                          bool(chip.svc_sc_success & (1u << b))};
            if (((event.address >> 4) & 3) != b) throw std::runtime_error("wrong cache bank");
            check_service(event, service(hart, mem), mem);
        }
        if (chip.psvc_val) {
            auto obs = service(chip.psvc_hart, mem);
            if (!chip.psvc_we || chip.psvc_addr != 0x108 || chip.psvc_data != 1 ||
                !obs.has_mem_op || !obs.mem_op.is_store || obs.mem_op.addr != mcore::kPeriphSimExit ||
                obs.mem_op.wdata != 1 || obs.mem_op.wstrb != 15)
                throw std::runtime_error("unexpected peripheral transaction");
        }
        for (unsigned h = 0; h < 4; ++h)
            if (waiting & (1u << h)) commit(chip, h, mem);
        return finished == 15;
    }
};
#else
struct DeviceRead {
    uint32_t address, word;
};

void compare(Chip &chip, mcore::Hart &cpu, mcore::DirectMem &mem, unsigned commits,
             std::deque<Service> &events, CounterReads &counters, std::deque<DeviceRead> &reads) {
    mcore::StepResult step;
    for (unsigned i = 0; i < 3 && !step.retired; ++i) {
        bool sampled = counters.prepare(cpu, mem, commits, chip.commit_wdata);
        step = cpu.step(mem);
        if (sampled != (step.retired && CounterReads::is_counter(step.inst)))
            throw std::runtime_error("retired counter instruction differs from the one sampled in execute");
    }
    const auto &obs = cpu.last_observation();
    if (obs.has_mem_op && obs.mem_op.addr < mcore::kPeriphBase) {
        if (events.empty()) throw std::runtime_error("retired a memory instruction without cache service");
        check_service(events.front(), obs, mem);
        events.pop_front();
    }
    uint32_t value = obs.wdata;
    if (obs.has_mem_op && !obs.mem_op.is_store) {
        const uint32_t addr = obs.mem_op.addr & ~3u;
        if (addr == mcore::kPeriphCtrlBase + 0x10 || addr == mcore::kPeriphCalibStatus) {
            if (reads.empty() || reads.front().address != addr)
                throw std::runtime_error("missing control register read");
            value = extract_load(obs.inst, obs.mem_op.addr, reads.front().word);
            reads.pop_front();
        }
    }
    if (!step.retired || chip.commit_pc != obs.pc || chip.commit_inst != obs.inst ||
        chip.commit_wen != obs.rd_wen ||
        (obs.rd_wen && (chip.commit_waddr != obs.rd || chip.commit_wdata != value))) {
        std::cerr << "commit " << commits << std::hex << ": chip pc " << chip.commit_pc
                  << " inst " << chip.commit_inst << " x" << unsigned(chip.commit_waddr)
                  << " = " << chip.commit_wdata << ", model pc " << obs.pc << " inst " << obs.inst
                  << " x" << unsigned(obs.rd) << " = " << value << "\n";
        throw std::runtime_error("retirement mismatch");
    }
    if (obs.rd_wen) cpu.set_x(obs.rd, value);
}
#endif

int main(int argc, char **argv) {
    if (argc != 5) return 2;
    Chip chip;
    Clocks clocks(std::stoul(argv[2]), std::stoul(argv[3]), std::stoul(argv[4]));
    chip.rst = 1;
    chip.clk = chip.ui_clk_ext = 0;
    chip.uart_rx = 1;
    chip.eval();
#ifdef QUAD
    mcore::DirectMem mem(nullptr, 4, false);
#else
    mcore::DirectMem mem(nullptr, 1, DDR_UART != 0);
#endif
    mcore::ElfImage image;
    std::string error;
    if (!mcore::load_elf32(argv[1], &mem, &image, &error) || image.entry != 0)
        throw std::runtime_error("cannot load boot ELF: " + error);
#ifdef QUAD
    auto &boot = chip.rootp->soc_mcore__DOT__u_bootram__DOT__mem;
    auto &ddr = chip.rootp->soc_mcore__DOT__g_ddrreal__DOT__u_ddr3__DOT__mem;
    FourHarts harts;
#else
    auto &boot = chip.rootp->soc_single__DOT__u_bootram__DOT__mem;
    auto &ddr = chip.rootp->soc_single__DOT__g_ddrreal__DOT__u_ddr3__DOT__mem;
    mcore::Hart cpu;
    cpu.reset();
    unsigned commits = 0, active_cycles = 0;
    bool exited = false;
    std::deque<Service> events;
    std::deque<DeviceRead> reads;
    CounterReads counters;
#endif
    preload(boot, mem, 0, 16384);
    preload(ddr, mem, mcore::kDdrBase, 256*1024);
    for (unsigned cycle = 0; cycle < 5000000; ++cycle) {
        chip.rst = cycle < 12;
        clocks.tick(chip);
        if (chip.rst) continue;
#ifdef QUAD
        if (harts.tick(chip, mem)) {
            compare_quad_memory(chip.rootp, ddr, mem);
            return 0;
        }
#else
        const auto *r = chip.rootp;
        // Sample the execute stage and device request before counting this commit.
        counters.sample(r->soc_single__DOT__u_core__DOT__x_advance &&
                        !r->soc_single__DOT__u_core__DOT__x_trap,
                        r->soc_single__DOT__u_core__DOT__pc_X, r->soc_single__DOT__u_core__DOT__inst_X,
                        ++active_cycles, commits, chip.commit_val);
        if (r->soc_single__DOT__pp_req_val && r->soc_single__DOT__pp_req_rdy &&
            !r->soc_single__DOT__pp_req_we) {
            const uint32_t addr = mcore::kPeriphBase | (r->soc_single__DOT__pp_req_addr & ~3u);
            if (addr == mcore::kPeriphCtrlBase + 0x10) reads.push_back({addr, commits});
            if (addr == mcore::kPeriphCalibStatus) reads.push_back({addr, r->soc_single__DOT__calib_ok});
        }
        if (chip.svc_val) {
            if (chip.svc_hart != 0)
                throw std::runtime_error("cache on the one-core chip reported a hart other than zero");
            events.push_back({chip.svc_addr, chip.svc_data, chip.svc_op,
                              bool(chip.svc_sc_success)});
        }
        if (chip.sim_exit_val) {
            if (chip.sim_exit_code != 1) throw std::runtime_error("program failed");
            exited = true;
        }
        if (chip.commit_val) {
            compare(chip, cpu, mem, commits++, events, counters, reads);
            if (mem.sim_exit_requested()) {
                if (!exited || !events.empty() || !reads.empty() || mem.sim_exit_value() != 1)
                    throw std::runtime_error("incomplete program exit");
                compare_single_memory(chip.rootp, ddr, mem);
                return 0;
            }
        }
#endif
    }
    throw std::runtime_error("program timed out");
}
