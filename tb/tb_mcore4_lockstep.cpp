// Compare the four-core chip with the model as each bank serves requests.
#include "instruction_counts.h"
#include <verilated.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Vsoc_mcore.h"
#include "Vsoc_mcore___024root.h"
#include "elf.h"
#include "hart.h"
#include "interrupt_check.h"
#include "interrupt_devices.h"
#include "counter_reads.h"
#include "mem.h"
#include "final_memory.h"
#include "serial_rx.h"
#include "device_reads.h"

#ifdef ISA_EXT_MONITOR
#include "isa_ext_monitor.h"
#endif

namespace {

constexpr unsigned kNumHarts = 4;
constexpr unsigned kNumBanks = 4;
constexpr uint32_t kLineBytes = 16;
constexpr uint8_t kOpRead = 0x00;
constexpr uint8_t kOpWrite = 0x01;
constexpr uint8_t kOpLr = 0x02;
constexpr uint8_t kOpSc = 0x03;
constexpr uint64_t kDefaultMaxCycles = 5000000;
constexpr uint64_t kDefaultScWindow = 100000;

struct Config {
  std::string handoff;
  std::string elf_path, uart_golden_path, uart_expected;
  uint32_t inj_seed = 0;
  uint64_t max_cycles = kDefaultMaxCycles;
  bool serial_input = false;
  bool constrained_sc_loop = false;
  bool local_sc_only = false;
  uint8_t expected_exit_harts = 0x0f;
  uint32_t expected_exit_code = 1;
};

struct TraceRecord {
  uint64_t cycle = 0;
  uint8_t hart = 0;
  uint32_t pc = 0;
  uint32_t inst = 0;
  bool wen = false;
  uint8_t rd = 0;
  uint32_t wdata = 0;
  bool retired = true;
};

struct ServiceRecord {
  uint64_t cycle = 0;
  uint8_t source = 0;  // bank 0..3, periph 4
  uint8_t hart = 0;
  uint8_t op = 0;      // cache op, or read=0/write=1 for periph
  uint32_t addr = 0;
  uint32_t data = 0;
  bool sc_success = false;
};

struct ExpectedStep {
  mcore::StepResult result;
  mcore::StepObservation obs;
  ServiceRecord service;
};


std::string hex8(uint32_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << std::setfill('0') << std::setw(8) << value;
  return out.str();
}

template <typename T>
void push_history(std::deque<T> *history, const T &record) {
  history->push_back(record);
  if (history->size() > 20) history->pop_front();
}

bool parse_u64(const char *text, uint64_t *value) {
  char *end = nullptr;
  const unsigned long long parsed = std::strtoull(text, &end, 0);
  if (end == text || *end != '\0') return false;
  *value = static_cast<uint64_t>(parsed);
  return true;
}

bool parse_args(int argc, char **argv, Config *config) {
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    uint64_t value = 0;
    if (arg == "--handoff" && i + 1 < argc) {
      config->handoff = argv[++i];
      if (config->handoff != "cache" && config->handoff != "device") return false;
    } else if (arg == "--elf" && i + 1 < argc) {
      config->elf_path = argv[++i];
    } else if (arg == "--inj-seed" && i + 1 < argc) {
      if (!parse_u64(argv[++i], &value) || value > 0xffffffffu) return false;
      config->inj_seed = static_cast<uint32_t>(value);
    } else if (arg == "--max-cycles" && i + 1 < argc) {
      if (!parse_u64(argv[++i], &config->max_cycles) || !config->max_cycles)
        return false;
    } else if (arg == "--local-sc-only") {
      config->local_sc_only = true;
    } else if (arg == "--constrained-sc-loop") {
      config->constrained_sc_loop = true;
#ifdef TEST_UART
    } else if (arg == "--serial-input") {
      config->serial_input = true;
    } else if (arg == "--uart-golden" && i + 1 < argc) {
      config->uart_golden_path = argv[++i];
#endif
    } else if (arg == "--exit-hart" && i + 1 < argc) {
      if (!parse_u64(argv[++i], &value) || value >= kNumHarts) return false;
      config->expected_exit_harts = static_cast<uint8_t>(1u << value);
    } else if (arg == "--sim-exit-code" && i + 1 < argc) {
      if (!parse_u64(argv[++i], &value) || value > 0xffffffffu) return false;
      config->expected_exit_code = static_cast<uint32_t>(value);
    } else {
      return false;
    }
  }
  return !config->elf_path.empty();
}

uint32_t wide32(const WData *words, unsigned slice) { return words[slice]; }

#define DBANK_CASE(B, MEMBER)                                                   \
  case B:                                                                       \
    return r->soc_mcore__DOT__g_dbank__BRA__##B##__KET____DOT__u_dbank__DOT__##MEMBER

uint8_t bank_state(const Vsoc_mcore___024root *r, unsigned bank) {
  switch (bank) { DBANK_CASE(0, state); DBANK_CASE(1, state);
                  DBANK_CASE(2, state); DBANK_CASE(3, state); }
  return 0xff;
}

#undef DBANK_CASE

class Simulation {
 public:
  explicit Simulation(const Config &config)
      : config_(config), mem_(nullptr, 4),
        harts_{mcore::Hart(0), mcore::Hart(1), mcore::Hart(2), mcore::Hart(3)} {
    std::string error;
    mcore::ElfImage image;
    if (!mcore::load_elf32(config_.elf_path, &mem_, &image, &error))
      throw std::runtime_error("ELF load failed: " + error);
    if (image.entry != mcore::kBootBase)
      throw std::runtime_error("expected reset entry at zero");
    if (!config_.handoff.empty()) handoff_pc_ = image.symbols.at("handoff_first");
    for (auto &hart : harts_) hart.reset(image.entry);
    top_.clk = 0;
    top_.uart_rx = 1;
    top_.rst = 1;
    top_.inj_seed = config_.inj_seed;
    top_.eval();
    preload_region(mcore::kBootBase, mcore::kBootSize, true);
    preload_region(mcore::kDdrBase, static_cast<uint32_t>(ddr_window_bytes()), false);
  }

  bool run() {
    for (unsigned i = 0; i < 4; ++i) tick();
    top_.rst = 0;
    for (cycle_ = 0; cycle_ < config_.max_cycles; ++cycle_) {
#ifdef TEST_UART
      if (config_.serial_input) drive_rx();
#endif
      top_.clk = 0;
      top_.eval();
#ifdef ISA_EXT_MONITOR
      isa_ext::sample(top_.rootp, cycle_);
#endif
      sample_interrupts();
      sample_counters();
      if (top_.rootp->soc_mcore__DOT__ctrl_req_val && top_.rootp->soc_mcore__DOT__ctrl_req_rdy)
        control_samples_.push_back(hart_commits_);
#ifdef TEST_UART
      sample_uart();
#endif
      if (top_.sim_exit_val) {
        sim_exit_seen_ = true;
        if (top_.sim_exit_code != config_.expected_exit_code)
          return fail("program wrote failure code " + hex8(top_.sim_exit_code));
      }

      const unsigned svc_mask = top_.svc_val & 0xfu;
      std::array<bool, kNumHarts> has_service{};
      std::array<bool, kNumHarts> has_sc_service{};
      for (unsigned bank = 0; bank < kNumBanks; ++bank) {
        if (((svc_mask >> bank) & 1u) == 0) continue;
        const unsigned hart = (top_.svc_hart >> (2 * bank)) & 3u;
        if (has_service[hart])
          return fail("one hart emitted two service events in one cycle: hart=" +
                      std::to_string(hart));
        has_service[hart] = true;
        has_sc_service[hart] = ((top_.svc_op >> (6 * bank)) & 0x3fu) == kOpSc;
      }
      if (top_.psvc_val) {
        const unsigned hart = top_.psvc_hart;
        if (has_service[hart])
          return fail("hart has simultaneous cache and periph service events: hart=" +
                      std::to_string(hart));
        has_service[hart] = true;
      }

      // Finish older commits before stepping the model for the next memory request.
      unsigned commit_pending = top_.commit_val & 0xfu;
      for (unsigned hart = 0; hart < kNumHarts; ++hart) {
        if (((commit_pending >> hart) & 1u) == 0) continue;
        const uint32_t inst = wide32(top_.commit_inst, hart);
        const uint32_t opcode = inst & 0x7fu;
        const bool ordinary = opcode != 0x03u && opcode != 0x23u && opcode != 0x2fu;
        const bool local_sc = opcode == 0x2fu && ((inst >> 27) & 0x1fu) == 0x03u &&
                              !has_sc_service[hart];
        if (!scoreboard_[hart].empty() || ordinary || local_sc) {
          if (!compare_commit(hart)) return false;
          commit_pending &= ~(1u << hart);
        }
      }

      // Check simultaneous requests in bank order, then check the peripheral request.
      for (unsigned bank = 0; bank < kNumBanks; ++bank)
        if ((svc_mask >> bank) & 1u)
          if (!compare_bank_service(bank)) return false;
      if (top_.psvc_val) {
        if (!compare_periph_service()) return false;
      }

      for (unsigned hart = 0; hart < kNumHarts; ++hart)
        if ((commit_pending >> hart) & 1u)
          if (!compare_commit(hart)) return false;

      // Match each service event before reusing the slot for the next request.
      if (!check_structure()) return false;

      if (all_done()) {
        if (!sim_exit_seen_) return fail("exit committed without exit pulse");
        if (!quiescent()) {
          tick();
          continue;
        }
        for (const auto &queue : scoreboard_)
          if (!queue.empty()) return fail("program exited before a serviced instruction retired");
        if (!accepted_.empty()) return fail("unmatched interrupt device request at exit");
        if (!control_samples_.empty()) return fail("unmatched control request at exit");
#ifdef TEST_UART
        if (!status_.empty() || !uart_reads_.empty()) return fail("unmatched UART read at exit");
#endif
        if (config_.constrained_sc_loop && sc_fail_waiting_)
          return fail("constrained SC loop ended without a later successful SC");
        if (top_.led != led_ || top_.sim_exit_code != mem_.sim_exit_value())
          return fail("final LED or SIM_EXIT register mismatch");
#ifdef TEST_UART
        if (config_.serial_input &&
            (serial_.bytes != input_ || !received_.empty() || interrupts_[0].entries != 5))
          return fail("serial echo, receive count or interrupt count");
#endif
        if (!check_uart_transcript()) return false;
        compare_quad_memory(top_.rootp, top_.rootp->soc_mcore__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem, mem_);
        if (!config_.handoff.empty()) {
          const unsigned kind = config_.handoff == "device" ? 0 : 1;
          if (!directed_handoff_ || verified_[kind] != handoffs_[kind])
            return fail("missed a request on the response edge or its later service");
        }
        unsigned lags = 0;
        for (const auto &hart : counters_) lags |= hart.retirement_lags;
        if (lags) std::cout << "minstret lag mask=" << lags << '\n';
        unsigned entries = 0;
        for (const auto &check : interrupts_) entries += check.entries;
        std::cout << "cycles=" << cycle_ << " interrupts=" << entries << " commits=" << commits_ << '\n';
        if (config_.inj_seed == 0) {
          if (top_.inj_ejstall_cn || top_.inj_ejstall_mi ||
              top_.inj_ejstall_md)
            return fail("ring counted a delayed reply with delays disabled");
        } else {
          if (!top_.inj_ejstall_cn)
            return fail("no cache ring reply was delayed");
          if (!config_.uart_golden_path.empty() &&
              (!top_.inj_ejstall_mi || !top_.inj_ejstall_md))
            return fail("firmware run missed a delayed instruction or data memory reply");
        }
        return true;
      }
      if (config_.constrained_sc_loop && sc_fail_waiting_ &&
          cycle_ - last_sc_success_cycle_ > kDefaultScWindow)
        return fail("no successful SC within this many clocks: " +
                    std::to_string(kDefaultScWindow));
      tick();
    }
    return fail("maximum cycle count exceeded");
  }

 private:
  std::array<CounterReads, kNumHarts> counters_;
  unsigned external_level_ = 0;
  std::array<InterruptCheck, 4> interrupts_;
  mcore::InterruptDevices devices_;
  struct Access { unsigned addr, lanes, data; };
  std::deque<Access> accepted_;
  void sample_interrupts() {
    auto *r = top_.rootp;
#define SOC(n) r->soc_mcore__DOT__##n
#define PIN(H,n) r->soc_mcore__DOT__g_core__BRA__##H##__KET____DOT__u_core__DOT__##n
#define P0(n) PIN(0,n)
#define P1(n) PIN(1,n)
#define P2(n) PIN(2,n)
#define P3(n) PIN(3,n)
#define CHECK(H,F) { \
    unsigned levels = devices_.levels(H) | (external_level_ << 11); \
    if (levels != unsigned((F(ext_irq) << 11) | (F(timer_irq) << 7) | (F(soft_irq) << 3))) \
      throw std::runtime_error("FAIL interrupt wiring on core " #H); \
    SAMPLE_INTERRUPTS(interrupts_[H], harts_[H], mem_, levels, F); \
  }
    CHECK(0,P0) CHECK(1,P1) CHECK(2,P2) CHECK(3,P3)
#undef CHECK
#undef P0
#undef P1
#undef P2
#undef P3
#undef PIN
    unsigned addr = SOC(parb_req_addr), lanes = 0, data = SOC(parb_req_wdata);
    if (SOC(parb_req_val) && SOC(parb_req_rdy) && devices_.mapped(addr)) {
      if (SOC(parb_req_we)) lanes = SOC(parb_req_wstrb);
      accepted_.push_back({addr, lanes, lanes ? data : devices_.read(addr)});
    }
    devices_.tick(addr, data, lanes);
#undef SOC
  }
  void sample_counters() {
#define CORE(H,F) top_.rootp->soc_mcore__DOT__g_core__BRA__##H##__KET____DOT__u_core__DOT__##F
#define SAMPLE(H) counters_[H].sample(CORE(H,x_advance) && !CORE(H,x_trap), CORE(H,pc_X), CORE(H,inst_X), \
                                      cycle_, hart_commits_[H], (top_.commit_val >> H) & 1)
    SAMPLE(0); SAMPLE(1); SAMPLE(2); SAMPLE(3);
#undef SAMPLE
#undef CORE
  }

  void tick() {
    top_.clk = 1;
    top_.eval();
    top_.clk = 0;
    top_.eval();
  }

  uint64_t ddr_window_bytes() const {
    const uint64_t lines = top_.rootp->soc_mcore__DOT__DDR_LINES;
    return lines * kLineBytes;
  }

  bool ddr_range_valid(uint32_t addr, uint32_t bytes) const {
    const uint64_t begin = addr;
    return begin >= mcore::kDdrBase &&
           begin + bytes <= static_cast<uint64_t>(mcore::kDdrBase) + ddr_window_bytes();
  }

  void preload_region(uint32_t base, uint32_t size, bool boot) {
    std::vector<uint8_t> bytes;
    if (!mem_.read_bytes(base, base + size, &bytes) || (bytes.size() & 15u))
      throw std::runtime_error("cannot read line-sized model preload at " + hex8(base));
    for (size_t line = 0; line < bytes.size() / 16; ++line) {
      auto &dst = boot ? top_.rootp->soc_mcore__DOT__u_bootram__DOT__mem[line]
                       : top_.rootp->soc_mcore__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem[line];
      for (unsigned word = 0; word < 4; ++word) {
        const size_t off = line * 16 + word * 4;
        dst[word] = static_cast<uint32_t>(bytes[off]) |
                    (static_cast<uint32_t>(bytes[off + 1]) << 8) |
                    (static_cast<uint32_t>(bytes[off + 2]) << 16) |
                    (static_cast<uint32_t>(bytes[off + 3]) << 24);
      }
    }
  }

  bool update_port(const char *name, unsigned port, bool req_val, bool req_rdy,
                   bool resp_val, bool resp_rdy, unsigned *outstanding) {
    const bool req_fire = req_val && req_rdy;
    const bool resp_fire = resp_val && resp_rdy;
    if (req_fire && *outstanding && !resp_fire)
      return fail(std::string(name) + std::to_string(port) + " accepted a second request");
    if (resp_fire && !*outstanding)
      return fail(std::string(name) + std::to_string(port) + " returned an orphan response");
    if (resp_fire) --*outstanding;
    if (req_fire) ++*outstanding;
    return *outstanding <= 1 || fail(std::string(name) + std::to_string(port) +
        " has more than one request outstanding");
  }

  bool core_req_val(unsigned h) const {
    const auto *r = top_.rootp;
#define CORE_CASE(B, M) case B: return r->soc_mcore__DOT__g_core__BRA__##B##__KET____DOT__##M
    switch (h) { CORE_CASE(0, dmem_req_val); CORE_CASE(1, dmem_req_val);
                 CORE_CASE(2, dmem_req_val); CORE_CASE(3, dmem_req_val); }
#undef CORE_CASE
    return false;
  }
  bool core_req_rdy(unsigned h) const {
    const auto *r = top_.rootp;
#define CORE_CASE(B, M) case B: return r->soc_mcore__DOT__g_core__BRA__##B##__KET____DOT__##M
    switch (h) { CORE_CASE(0, dmem_req_rdy); CORE_CASE(1, dmem_req_rdy);
                 CORE_CASE(2, dmem_req_rdy); CORE_CASE(3, dmem_req_rdy); }
#undef CORE_CASE
    return false;
  }
  bool core_resp_val(unsigned h) const {
    const auto *r = top_.rootp;
#define CORE_CASE(B, M) case B: return r->soc_mcore__DOT__g_core__BRA__##B##__KET____DOT__##M
    switch (h) { CORE_CASE(0, dmem_resp_val); CORE_CASE(1, dmem_resp_val);
                 CORE_CASE(2, dmem_resp_val); CORE_CASE(3, dmem_resp_val); }
#undef CORE_CASE
    return false;
  }
  bool core_resp_rdy(unsigned h) const {
    const auto *r = top_.rootp;
#define CORE_CASE(B, M) case B: return r->soc_mcore__DOT__g_core__BRA__##B##__KET____DOT__##M
    switch (h) { CORE_CASE(0, dmem_resp_rdy); CORE_CASE(1, dmem_resp_rdy);
                 CORE_CASE(2, dmem_resp_rdy); CORE_CASE(3, dmem_resp_rdy); }
#undef CORE_CASE
    return false;
  }
  bool core_req_periph(unsigned h) const {
    const auto *r = top_.rootp;
#define CORE_CASE(B, M) case B: return r->soc_mcore__DOT__g_core__BRA__##B##__KET____DOT__##M
    switch (h) { CORE_CASE(0, dmem_req_periph); CORE_CASE(1, dmem_req_periph);
                 CORE_CASE(2, dmem_req_periph); CORE_CASE(3, dmem_req_periph); }
#undef CORE_CASE
    return false;
  }

  bool check_structure() {
    auto *r = top_.rootp;
    if (config_.local_sc_only) {
      for (unsigned h = 0; h < kNumHarts; ++h) {
        const uint8_t op = (r->soc_mcore__DOT__cn_core_req_op >> (6 * h)) & 0x3fu;
        if (((r->soc_mcore__DOT__cn_core_req_val >> h) & 1u) && op == kOpSc)
          return fail("SC reached the cache after LR reserved a different bank: hart=" +
                      std::to_string(h));
      }
    }
    for (unsigned h = 0; h < kNumHarts; ++h) {
      if (!update_port("I$ hart ", h,
                       (r->soc_mcore__DOT__imemnet_up_req_val >> h) & 1u,
                       (r->soc_mcore__DOT__imemnet_up_req_rdy >> h) & 1u,
                       (r->soc_mcore__DOT__imemnet_up_resp_val >> h) & 1u,
                       (r->soc_mcore__DOT__imemnet_up_resp_rdy >> h) & 1u,
                       &ic_outstanding_[h])) return false;
    }
    for (unsigned bank = 0; bank < kNumBanks; ++bank) {
      if (!update_port("D$ memory bank ", bank,
                       (r->soc_mcore__DOT__dmemnet_up_req_val >> bank) & 1u,
                       (r->soc_mcore__DOT__dmemnet_up_req_rdy >> bank) & 1u,
                       (r->soc_mcore__DOT__dmemnet_up_resp_val >> bank) & 1u,
                       (r->soc_mcore__DOT__dmemnet_up_resp_rdy >> bank) & 1u,
                       &dc_mem_outstanding_[bank])) return false;

      bool req_fire = ((r->soc_mcore__DOT__cn_bank_req_val >> bank) & 1u) &&
                      ((r->soc_mcore__DOT__cn_bank_req_rdy >> bank) & 1u);
      const bool resp_fire = ((r->soc_mcore__DOT__cn_bank_resp_val >> bank) & 1u) &&
                             ((r->soc_mcore__DOT__cn_bank_resp_rdy >> bank) & 1u);
      if (bank_tx_active_[bank] && bank_state(r, bank) == 0)
        return fail("bank FSM returned idle before response: bank=" + std::to_string(bank));
      if (resp_fire) {
        if (!bank_tx_active_[bank])
          return fail("bank response without accepted request: bank=" + std::to_string(bank) +
                      " state=" + std::to_string(bank_state(r, bank)) +
                      " req_val=" + std::to_string((r->soc_mcore__DOT__cn_bank_req_val >> bank) & 1u) +
                      " req_rdy=" + std::to_string((r->soc_mcore__DOT__cn_bank_req_rdy >> bank) & 1u) +
                      " svc_mask=" + std::to_string(static_cast<unsigned>(top_.svc_val)));
        if (!bank_tx_serviced_[bank])
          return fail("bank response without exactly one svc: bank=" + std::to_string(bank) +
                      " state=" + std::to_string(bank_state(r, bank)) +
                      " svc_mask=" + std::to_string(static_cast<unsigned>(top_.svc_val)) +
                      " accepted_op=" + std::to_string(bank_tx_op_[bank]) +
                      " accepted_hart=" + std::to_string(bank_tx_hart_[bank]) +
                      " accepted_addr=" + hex8(bank_tx_addr_[bank]));
        if (req_fire && !(bank_state(r, bank) == 10 /* W */ ||
                         (bank_state(r, bank) == 1 /* TC */ && bank_tx_op_[bank] == kOpRead)))
          return fail("bank same-cycle turnover requires TC READ or W: bank=" +
                      std::to_string(bank) + " state=" +
                      std::to_string(bank_state(r, bank)) + " retiring_op=" +
                      std::to_string(bank_tx_op_[bank]));
        bank_tx_active_[bank] = false;
      }
      if (req_fire) {
        if (bank_tx_active_[bank])
          return fail("blocking bank accepted an interleaving request: bank=" +
                      std::to_string(bank));
        // Finish the old response first. A cache hit can accept the next request on this edge.
        bank_tx_active_[bank] = true;
        bank_tx_serviced_[bank] = false;
        bank_tx_op_[bank] = (r->soc_mcore__DOT__cn_bank_req_op >> (6 * bank)) & 0x3f;
        bank_tx_strobe_[bank] = (r->soc_mcore__DOT__cn_bank_req_wstrb >> (4 * bank)) & 15;
        bank_tx_data_[bank] = wide32(r->soc_mcore__DOT__cn_bank_req_wdata, bank);
        bank_tx_hart_[bank] = (r->soc_mcore__DOT__cn_bank_req_hart >> (2 * bank)) & 3u;
        bank_tx_addr_[bank] = wide32(r->soc_mcore__DOT__cn_bank_req_addr, bank);
      }
    }

    for (unsigned h = 0; h < kNumHarts; ++h) {
      bool req_fire = core_req_val(h) && core_req_rdy(h);
      const bool resp_fire = core_resp_val(h) && core_resp_rdy(h);
      if (resp_fire) {
        if (!core_tx_active_[h])
          return fail("core dmem response without request: hart=" + std::to_string(h));
        if (core_tx_periph_[h]) {
          // Save the request until its service pulse appears on the next edge.
          if (pending_periph_[h].valid)
            return fail("second peripheral response arrived before its first service pulse");
          const int handoff=req_fire ? (core_req_periph(h)?0:1) : -1;
          pending_periph_[h]={true,core_tx_addr_[h],core_tx_op_[h],cycle_,handoff, core_strobe_[h]};
          if(handoff>=0) ++handoffs_[handoff];
        } else if (!core_tx_serviced_[h]) {
          return fail("core dmem response without service: hart=" + std::to_string(h));
        }
        core_tx_active_[h] = false;
      }
      if (req_fire) {
        if (core_tx_active_[h])
          return fail("core accepted second dmem request: hart=" + std::to_string(h));
        core_tx_active_[h] = true;
        core_tx_serviced_[h] = false;
        core_tx_periph_[h] = core_req_periph(h);
        core_strobe_[h] = (r->soc_mcore__DOT__pp_req_wstrb >> (4*h)) & 15;
        core_tx_addr_[h] = wide32(r->soc_mcore__DOT__cn_core_req_addr,h);
        core_tx_op_[h] = (r->soc_mcore__DOT__cn_core_req_op >> (6*h)) & 0x3fu;
      }
    }
    return true;
  }

  bool next_model_step(unsigned hart, ExpectedStep *step, uint32_t *rs2 = nullptr) {
    unsigned consecutive_traps = 0;
    while (true) {
      if (rs2) {
        uint32_t inst = 0;
        if (mem_.peek32(harts_[hart].pc(), &inst)) *rs2 = harts_[hart].x((inst >> 20) & 31);
      }
      const bool sampled = counters_[hart].prepare(harts_[hart], mem_, hart_commits_[hart],
                                                  wide32(top_.commit_wdata, hart));
      step->result = harts_[hart].execute(mem_, interrupts_[hart].execute_levels(harts_[hart]));
      step->obs = harts_[hart].last_observation();
      if (sampled != (step->obs.retired && CounterReads::is_counter(step->obs.inst)))
        return fail("retired counter instruction differs from the one sampled in execute");
      push_history(&model_history_[hart],
                   TraceRecord{cycle_, static_cast<uint8_t>(hart), step->obs.pc,
                               step->obs.inst, step->obs.rd_wen, step->obs.rd,
                               step->obs.wdata, step->obs.retired});
      if (!step->result.trapped) return true;
      if (++consecutive_traps > 64)
        return fail("more than 64 consecutive trap steps: hart=" + std::to_string(hart));
      if (step->obs.retired || step->obs.rd_wen || step->obs.has_mem_op)
        return fail("trap step reported retirement/side effect: hart=" + std::to_string(hart));
    }
  }

  bool decode_cache_service(unsigned hart, ExpectedStep *step,
                            ServiceRecord *event) {
    const auto &obs = step->obs;
    if (!step->result.retired || !obs.retired || !obs.has_mem_op)
      return fail("bank svc did not correspond to a model memory transaction: hart=" +
                  std::to_string(hart));
    if (mcore::periph_data_access_valid(obs.mem_op.addr, 1))
      return fail("peripheral model transaction appeared on bank svc");
    event->hart = hart;
    event->addr = obs.mem_op.addr & ~3u;
    const uint32_t opcode = obs.inst & 0x7fu;
    if (opcode == 0x03u) event->op = kOpRead;
    else if (opcode == 0x23u) event->op = kOpWrite;
    else if (opcode == 0x2fu) {
      const uint8_t funct5 = (obs.inst >> 27) & 0x1fu;
      if (funct5 == 0x02u) event->op = kOpLr;
      else if (funct5 == 0x03u) {
        event->op = kOpSc;
        event->sc_success = obs.mem_op.is_store;
      } else event->op = 0x20u | funct5;
    } else return fail("bank svc model instruction is not load/store/atomic");
    if (event->op == kOpSc && !event->sc_success) {
      event->data = 0;
    } else if (!mem_.peek32(event->addr, &event->data)) {
      return fail("cannot read model word for bank svc");
    }
    return true;
  }

  bool populate_scoreboard(unsigned hart, const ExpectedStep &step) {
    if (!scoreboard_[hart].empty())
      return fail("second service before the previous instruction retired: hart=" + std::to_string(hart));
    scoreboard_[hart].push_back(step);
    return true;
  }

  bool compare_bank_service(unsigned bank) {
    const uint32_t addr = wide32(top_.svc_addr, bank);
    const uint32_t data = wide32(top_.svc_data, bank);
    const uint8_t hart = (top_.svc_hart >> (2 * bank)) & 3u;
    const uint8_t op = (top_.svc_op >> (6 * bank)) & 0x3fu;
    const bool sc_success = (top_.svc_sc_success >> bank) & 1u;
    const ServiceRecord rtl{cycle_, static_cast<uint8_t>(bank), hart, op, addr,
                            data, sc_success};
    push_history(&rtl_svc_history_, rtl);
    if (((addr >> 4) & 3u) != bank)
      return fail("bank-local svc addr[5:4] mismatch: bank=" + std::to_string(bank) +
                  " addr=" + hex8(addr));
    if ((addr >> 28) == 4 && !ddr_range_valid(addr, 4))
      return fail("bank svc outside DDR stand-in: " + hex8(addr));
    if (!bank_tx_active_[bank] || bank_tx_serviced_[bank])
      return fail("orphan/duplicate bank service: bank=" + std::to_string(bank));
    if (bank_tx_op_[bank] != op || bank_tx_hart_[bank] != hart ||
        bank_tx_addr_[bank] != addr)
      return fail("bank svc does not match accepted transaction: bank=" + std::to_string(bank));
    if (!core_tx_active_[hart] || core_tx_serviced_[hart] || core_tx_periph_[hart] ||
        core_tx_addr_[hart] != addr || core_tx_op_[hart] != op)
      return fail("bank svc does not match one live cache request: hart=" + std::to_string(hart));
    bank_tx_serviced_[bank] = true;
    core_tx_serviced_[hart] = true;

    ExpectedStep step;
    uint32_t operand = 0;
    const bool atomic_write = op == kOpSc || (op & 0x20);
    if (!next_model_step(hart, &step, atomic_write ? &operand : nullptr)) return false;
    ServiceRecord expected;
    expected.cycle = cycle_;
    expected.source = bank;
    if (!decode_cache_service(hart, &step, &expected)) return false;
    if (op == kOpWrite) {
      const auto &store = step.obs.mem_op;
      if (bank_tx_strobe_[bank] != store.wstrb || bank_tx_data_[bank] != expected_bus_store(step.obs))
        return fail("bank store byte enables or write data differ at " + hex8(addr));
    }
    if (atomic_write && (bank_tx_strobe_[bank] != 15 || bank_tx_data_[bank] != operand))
      return fail("atomic write operand or byte enables differ at " + hex8(addr));
    if ((op == kOpRead || op == kOpLr) && bank_tx_strobe_[bank])
      return fail("read request asserted write strobes at " + hex8(addr));
    step.service = expected;
    push_history(&model_svc_history_, expected);
    if (rtl.hart != expected.hart || rtl.op != expected.op ||
        rtl.addr != expected.addr || rtl.data != expected.data ||
        rtl.sc_success != expected.sc_success) {
      std::ostringstream reason;
      reason << "bank svc mismatch source=" << bank << " RTL hart="
             << static_cast<unsigned>(rtl.hart) << " op=0x" << std::hex
             << static_cast<unsigned>(rtl.op) << " addr=" << hex8(rtl.addr)
             << " data=" << hex8(rtl.data) << " sc=" << rtl.sc_success
             << "; MODEL hart=" << std::dec << static_cast<unsigned>(expected.hart)
             << " op=0x" << std::hex << static_cast<unsigned>(expected.op)
             << " addr=" << hex8(expected.addr) << " data=" << hex8(expected.data)
             << " sc=" << expected.sc_success;
      return fail(reason.str());
    }
    if (op == kOpSc) {
      if (sc_success) {
        last_sc_success_cycle_ = cycle_;
        sc_fail_waiting_ = false;
      } else if (config_.constrained_sc_loop) {
        if (!sc_fail_waiting_) last_sc_success_cycle_ = cycle_;
        sc_fail_waiting_ = true;
      }
    }
    if (!populate_scoreboard(hart, step)) return false;
    return true;
  }

  uint32_t expected_bus_store(const mcore::StepObservation &obs) const {
    const uint32_t strobe = obs.mem_op.wstrb;
    if (strobe == 1 || strobe == 2 || strobe == 4 || strobe == 8) {
      unsigned lane = 0;
      while (((strobe >> lane) & 1u) == 0) ++lane;
      const uint32_t byte = (obs.mem_op.wdata >> (8 * lane)) & 0xffu;
      return byte * 0x01010101u;
    }
    if (strobe == 3 || strobe == 12) {
      const unsigned shift = strobe == 12 ? 16 : 0;
      const uint32_t half = (obs.mem_op.wdata >> shift) & 0xffffu;
      return half | (half << 16);
    }
    return obs.mem_op.wdata;
  }

#ifdef TEST_UART
  const std::string input_ = "rV!";
  uint64_t start_ = UINT64_MAX;
  unsigned ie_ = 0;
  std::deque<unsigned> received_, uart_reads_;

  void drive_rx() {
    if (start_ == UINT64_MAX && top_.led == 1) start_ = cycle_;
    if (cycle_ < start_) return;
    unsigned clocks = top_.rootp->soc_mcore__DOT__P_UART_CLK_DIV;
    unsigned bit = (cycle_ - start_) / clocks;
    if (bit / 10 < input_.size()) {
      unsigned frame = 512 | (unsigned(input_[bit / 10]) << 1);
      top_.uart_rx = (frame >> (bit % 10)) & 1;
    } else top_.uart_rx = 1;
  }

  void sample_uart() {
    const auto *r = top_.rootp;
    const unsigned clocks = r->soc_mcore__DOT__P_UART_CLK_DIV;
    serial_.sample(top_.uart_tx, cycle_, clocks);
#define UART(F) r->soc_mcore__DOT__g_uart__DOT__u_uart__DOT__##F
    bool fire = UART(sel) && !UART(ready);
    unsigned addr = UART(addr) / 4, lanes = UART(wstrb);
    unsigned ip = (unsigned(status_.tx_empty()) << 1) | !received_.empty();
    status_.sample(cycle_, clocks, fire, UART(addr), lanes, !received_.empty());
    if (fire && addr == 2 && (lanes & 1)) ie_ = UART(wdata) & 3;
    if (fire && !lanes && addr != 1) {
      unsigned head = received_.empty() ? 0 : received_.front();
      uart_reads_.push_back(addr == 0 ? head : addr == 2 ? ie_ : ip);
      if (addr == 0 && !received_.empty()) received_.pop_front();
    }
    // Two synchronizer clocks, then sample halfway through the stop bit.
    if (cycle_ >= start_) {
      unsigned elapsed = cycle_ - start_;
      unsigned byte = elapsed / (10 * clocks);
      if (byte < input_.size() && elapsed % (10 * clocks) == 2 + 9 * clocks + clocks / 2)
        received_.push_back(input_[byte]);
    }
    external_level_ = !!(ie_ & ((unsigned(status_.tx_empty()) << 1) | !received_.empty()));
#undef UART
  }
  UartStatus status_;
#endif

  bool check_device_read(uint32_t addr, uint32_t data, uint32_t *word) {
    uint32_t expected = 0;
    if (devices_.mapped(addr & 4095)) expected = accepted_.front().data;
    if (addr == mcore::kPeriphVersion) expected = mcore::kBuildVersion;
    if (addr == mcore::kPeriphNumCores) expected = kNumHarts;
    if (addr == mcore::kPeriphSimExit) expected = mem_.sim_exit_value();
    if (addr == mcore::kPeriphLed) expected = led_;
    if (addr >= mcore::kPeriphCtrlBase + 0x10 && addr < mcore::kPeriphCtrlBase + 0x20)
      expected = control_samples_.front()[(addr >> 2) & 3];
#ifdef TEST_UART
    if (addr == mcore::kPeriphUartStatus) {
      expected = status_.read();
    } else if (addr < mcore::kPeriphBase + 16) {
      if (uart_reads_.empty()) return fail("UART reply without accepted read");
      expected = uart_reads_.front();
      uart_reads_.pop_front();
    }
#endif
    *word = expected;
    return data == expected || fail("device read " + hex8(addr) + " expected " + hex8(expected)
                                    + " got " + hex8(data));
  }

  bool compare_periph_service() {
    const uint8_t hart = top_.psvc_hart;
    const bool write = top_.psvc_we;
    uint32_t addr = mcore::kPeriphBase | top_.psvc_addr;
    const ServiceRecord rtl{cycle_, 4, hart, static_cast<uint8_t>(write), addr,
                            top_.psvc_data, false};
    push_history(&rtl_svc_history_, rtl);
    if (!mcore::periph_data_access_valid(addr, 4))
      return fail("peripheral service address outside the device page " + hex8(addr));
    auto &pending=pending_periph_[hart];
    if (!pending.valid)
      return fail("periph svc without pending completed request: hart=" + std::to_string(hart));
    if(addr!=(pending.addr & ~3u) || write!=(pending.op==kOpWrite))
      return fail("service pulse differs from the completed request: hart="+std::to_string(hart));
    if(cycle_!=pending.response_edge+1)
      return fail("service pulse arrived on the wrong clock edge");
    ExpectedStep step;
    if (!next_model_step(hart, &step)) return false;
    if (!step.result.retired || !step.obs.retired || !step.obs.has_mem_op ||
        !mcore::periph_data_access_valid(step.obs.mem_op.addr, 1))
      return fail("periph svc did not correspond to model periph transaction: hart=" +
                  std::to_string(hart));
    const bool expected_write = (step.obs.inst & 0x7fu) == 0x23u;
    if (!expected_write && (step.obs.inst & 0x7fu) != 0x03u)
      return fail("unexpected model opcode for a device access");
    const uint32_t expected_addr = step.obs.mem_op.addr & ~3u;
    if (write != expected_write || addr != expected_addr)
      return fail("periph svc op/addr mismatch: hart=" + std::to_string(hart) +
                  " RTL addr=" + hex8(addr) + " MODEL addr=" + hex8(expected_addr));
    const bool control = addr >= mcore::kPeriphCtrlBase && addr < mcore::kPeriphCtrlBase + 256;
    if (control && control_samples_.empty()) return fail("control service without accepted request");
    bool irq_device = devices_.mapped(addr & 4095);
    if (irq_device && (accepted_.empty() || accepted_.front().addr != (addr & 4095) ||
        accepted_.front().lanes != pending.strobe || (write && accepted_.front().data != rtl.data)))
      return fail("interrupt device acceptance differs from the completed request");
    uint32_t expected_data = 0;
    if (write) {
      if (pending.strobe != step.obs.mem_op.wstrb) return fail("device store strobe mismatch");
      expected_data = expected_bus_store(step.obs);
      if (expected_data != rtl.data)
        return fail("periph write-data mismatch: hart=" + std::to_string(hart) +
                    " RTL=" + hex8(rtl.data) + " MODEL=" + hex8(expected_data));
      if (addr == mcore::kPeriphLed && (step.obs.mem_op.wstrb & 1))
        led_ = expected_data & 15;
      if (addr == mcore::kPeriphSimExit) {
        if (((config_.expected_exit_harts >> hart) & 1u) == 0)
          return fail("unexpected SIM_EXIT writer: hart=" + std::to_string(hart));
        if (mem_.sim_exit_value() != config_.expected_exit_code)
          return fail("program wrote failure code " + hex8(rtl.data));
      }
    } else {
      if (!check_device_read(addr, rtl.data, &expected_data)) return false;
      const uint32_t value = extract_load(step.obs.inst, step.obs.mem_op.addr, expected_data);
      step.result.rd_value = value;
      step.obs.wdata = value;
      harts_[hart].set_x(step.obs.rd, value);
    }
    if (irq_device) accepted_.pop_front();
    if (control) control_samples_.pop_front();
    step.service = ServiceRecord{cycle_, 4, hart, static_cast<uint8_t>(write),
                                 expected_addr, expected_data, false};
    push_history(&model_svc_history_, step.service);
    if (!populate_scoreboard(hart, step)) return false;
    if (write && addr == mcore::kPeriphUartTx) {
      if (!config_.uart_golden_path.empty() && hart != 0)
        return fail("UART transcript write came from nonzero hart=" +
                    std::to_string(hart));
      uart_transcript_.push_back(static_cast<char>(rtl.data & 0xffu));
    }
    if (pending.handoff >= 0) {
      ++verified_[pending.handoff];
      if (step.obs.pc == handoff_pc_ && pending.handoff == (config_.handoff == "device" ? 0 : 1))
        directed_handoff_ = true;
    }
    pending.valid = false;
    return true;
  }

  bool compare_commit(unsigned hart) {
    TraceRecord rtl{cycle_, static_cast<uint8_t>(hart),
                          wide32(top_.commit_pc, hart), wide32(top_.commit_inst, hart),
                          static_cast<bool>((top_.commit_wen >> hart) & 1u),
                          static_cast<uint8_t>((top_.commit_waddr >> (5 * hart)) & 31u),
                          wide32(top_.commit_wdata, hart), true};
    push_history(&rtl_history_[hart], rtl);
    ExpectedStep step;
    if (!scoreboard_[hart].empty()) {
      step = scoreboard_[hart].front();
      scoreboard_[hart].pop_front();
    } else {
      if (!next_model_step(hart, &step)) return false;
      if (step.obs.has_mem_op)
        return fail("memory instruction retired before its request was served: hart=" +
                    std::to_string(hart) + " pc=" + hex8(rtl.pc));
    }
    const auto &obs = step.obs;
    if (!step.result.retired || !obs.retired)
      return fail("model did not retire for commit: hart=" + std::to_string(hart));
    if (rtl.pc != obs.pc || rtl.inst != obs.inst || rtl.wen != obs.rd_wen ||
        (rtl.wen && (rtl.rd != obs.rd || rtl.wdata != obs.wdata))) {
      std::ostringstream reason;
      reason << "commit mismatch hart=" << hart << " RTL pc=" << hex8(rtl.pc)
             << " inst=" << hex8(rtl.inst) << " wen=" << rtl.wen;
      if (rtl.wen) reason << " rd=x" << static_cast<unsigned>(rtl.rd)
                          << " data=" << hex8(rtl.wdata);
      reason << "; MODEL pc=" << hex8(obs.pc) << " inst=" << hex8(obs.inst)
             << " wen=" << obs.rd_wen;
      if (obs.rd_wen) reason << " rd=x" << static_cast<unsigned>(obs.rd)
                             << " data=" << hex8(obs.wdata);
      return fail(reason.str());
    }
    counts_.retire(rtl.pc, rtl.inst, rtl.wdata);
    ++commits_;
    ++hart_commits_[hart];
    if (obs.has_mem_op && obs.mem_op.is_store &&
        obs.mem_op.addr == mcore::kPeriphSimExit) {
      if (done_committed_[hart])
        return fail("duplicate SIM_EXIT commit: hart=" + std::to_string(hart));
      done_committed_[hart] = true;
    }
    return true;
  }


  bool all_done() const {
    for (unsigned hart = 0; hart < kNumHarts; ++hart)
      if (((config_.expected_exit_harts >> hart) & 1u) && !done_committed_[hart])
        return false;
    return true;
  }

  bool check_uart_transcript() {
    if (config_.uart_golden_path.empty()) return true;
#ifdef TEST_UART
    if (serial_.bytes != config_.uart_expected) return fail("serial TX bytes differ from fixture");
#endif
    if (uart_transcript_ == config_.uart_expected) return true;
    const size_t common = std::min(uart_transcript_.size(), config_.uart_expected.size());
    size_t mismatch = 0;
    while (mismatch < common && uart_transcript_[mismatch] == config_.uart_expected[mismatch])
      ++mismatch;
    std::ostringstream reason;
    reason << "UART transcript mismatch at byte " << mismatch
           << " RTL bytes=" << uart_transcript_.size()
           << " GOLDEN bytes=" << config_.uart_expected.size();
    if (mismatch < uart_transcript_.size())
      reason << " RTL=" << hex8(static_cast<uint8_t>(uart_transcript_[mismatch]));
    if (mismatch < config_.uart_expected.size())
      reason << " GOLDEN=" << hex8(static_cast<uint8_t>(config_.uart_expected[mismatch]));
    return fail(reason.str());
  }

  bool quiescent() const {
#ifdef TEST_UART
    if (serial_.busy() || top_.rootp->soc_mcore__DOT__g_uart__DOT__u_uart__DOT__tx_busy ||
        !top_.rootp->soc_mcore__DOT__g_uart__DOT__u_uart__DOT__txf_empty) return false;
#endif
    const auto *r = top_.rootp;
    for (unsigned h = 0; h < kNumHarts; ++h)
      if (ic_outstanding_[h] || core_tx_active_[h] || pending_periph_[h].valid) return false;
    for (unsigned b = 0; b < kNumBanks; ++b)
      if (dc_mem_outstanding_[b] || bank_tx_active_[b]) return false;
    return r->soc_mcore__DOT__cn_core_req_val == 0 &&
           r->soc_mcore__DOT__cn_core_resp_val == 0 &&
           r->soc_mcore__DOT__dmemnet_up_req_val == 0 &&
           r->soc_mcore__DOT__dmemnet_up_resp_val == 0 &&
           r->soc_mcore__DOT__imemnet_up_req_val == 0 &&
           r->soc_mcore__DOT__imemnet_up_resp_val == 0 &&
           r->soc_mcore__DOT__pp_req_val == 0 && r->soc_mcore__DOT__pp_resp_val == 0 &&
           !r->soc_mcore__DOT__route_pend_r;
  }

  bool fail(const std::string &reason) {
    std::cerr << "DIVERGENCE cycle=" << cycle_ << ": " << reason << '\n';
    for (unsigned h = 0; h < kNumHarts; ++h) {
      std::cerr << "--- hart " << h << " RTL commit tail ---\n";
      for (const auto &x : rtl_history_[h])
        std::cerr << "RTL cycle=" << x.cycle << " hart=" << unsigned(x.hart)
                  << " pc=" << hex8(x.pc) << " inst=" << hex8(x.inst)
                  << " wen=" << x.wen << " rd=" << unsigned(x.rd)
                  << " data=" << hex8(x.wdata) << '\n';
      std::cerr << "--- hart " << h << " MODEL commit/step tail ---\n";
      for (const auto &x : model_history_[h])
        std::cerr << "MODEL cycle=" << x.cycle << " hart=" << unsigned(x.hart)
                  << " pc=" << hex8(x.pc) << " inst=" << hex8(x.inst)
                  << " retired=" << x.retired << " wen=" << x.wen
                  << " rd=" << unsigned(x.rd) << " data=" << hex8(x.wdata) << '\n';
    }
    std::cerr << "--- RTL global service tail ---\n";
    for (const auto &x : rtl_svc_history_)
      std::cerr << "RTL-SVC cycle=" << x.cycle << " source=" << unsigned(x.source)
                << " hart=" << unsigned(x.hart) << " op=0x" << std::hex
                << unsigned(x.op) << std::dec << " addr=" << hex8(x.addr)
                << " data=" << hex8(x.data) << " sc=" << x.sc_success << '\n';
    std::cerr << "--- MODEL global service tail ---\n";
    for (const auto &x : model_svc_history_)
      std::cerr << "MODEL-SVC cycle=" << x.cycle << " source=" << unsigned(x.source)
                << " hart=" << unsigned(x.hart) << " op=0x" << std::hex
                << unsigned(x.op) << std::dec << " addr=" << hex8(x.addr)
                << " data=" << hex8(x.data) << " sc=" << x.sc_success << '\n';
    return false;
  }

  std::array<uint32_t,kNumHarts> core_tx_addr_{};
  std::array<uint8_t,kNumHarts> core_tx_op_{}, core_strobe_{};
  std::deque<std::array<uint64_t, 4>> control_samples_;
  uint32_t led_ = 0;
#ifdef TEST_UART
  SerialRx serial_;
#endif
  Config config_;
  Vsoc_mcore top_;
  mcore::DirectMem mem_;
  std::array<mcore::Hart, kNumHarts> harts_;
  std::array<std::deque<ExpectedStep>, kNumHarts> scoreboard_;
  std::array<std::deque<TraceRecord>, kNumHarts> rtl_history_;
  std::array<std::deque<TraceRecord>, kNumHarts> model_history_;
  std::deque<ServiceRecord> rtl_svc_history_, model_svc_history_;
  std::array<unsigned, kNumHarts> ic_outstanding_{};
  std::array<unsigned, kNumBanks> dc_mem_outstanding_{};
  std::array<bool, kNumHarts> core_tx_active_{}, core_tx_serviced_{},
      core_tx_periph_{};
  struct PendingPeriph {
    bool valid = false;
    uint32_t addr = 0;
    uint8_t op = 0;
    uint64_t response_edge = 0;
    int handoff = -1;
    uint8_t strobe = 0;
  };
  std::array<PendingPeriph,kNumHarts> pending_periph_{};
  std::array<uint64_t,2> handoffs_{},verified_{};
  std::array<bool, kNumBanks> bank_tx_active_{}, bank_tx_serviced_{};
  std::array<uint8_t, kNumBanks> bank_tx_op_{}, bank_tx_hart_{};
  std::array<uint32_t, kNumBanks> bank_tx_addr_{}, bank_tx_strobe_{}, bank_tx_data_{};
  std::array<bool, kNumHarts> done_committed_{};
  uint32_t handoff_pc_ = 0;
  bool directed_handoff_ = false;
  std::string uart_transcript_;
  std::array<uint64_t, kNumHarts> hart_commits_{};
  InstructionCounts counts_;
  uint64_t cycle_ = 0, commits_ = 0;
  uint64_t last_sc_success_cycle_ = 0;
  bool sc_fail_waiting_ = false, sim_exit_seen_ = false;
};


}  // namespace

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  Config config;
  if (!parse_args(argc, argv, &config)) {
    std::cerr << "invalid arguments for the four-core chip test\n";
    return 2;
  }
  try {
    if (!config.uart_golden_path.empty()) {
      std::ifstream golden(config.uart_golden_path, std::ios::in | std::ios::binary);
      if (!golden) throw std::runtime_error("cannot open expected UART output");
      config.uart_expected.assign(std::istreambuf_iterator<char>(golden),
                                  std::istreambuf_iterator<char>());
      if (config.uart_expected.empty())
        throw std::runtime_error("expected UART output file is empty");
    }
    Simulation sim(config);
    return sim.run() ? 0 : 1;
  } catch (const std::exception &e) {
    std::cerr << "error: " << e.what() << '\n';
    return 2;
  }
}
