// Compare the one-core chip's retired instructions, cache accesses and final RAM with the model.
#include "instruction_counts.h"
#include <verilated.h>

#include <cstdint>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <random>
#include "serial_rx.h"
#include <vector>

#include "Vsoc_single.h"
#include "Vsoc_single___024root.h"
#include "elf.h"
#include "hart.h"
#include "counter_reads.h"
#include "mem.h"
#include "final_memory.h"
#include "device_reads.h"

#ifdef ISA_EXT_MONITOR
#include "isa_ext_monitor.h"
#endif

namespace {

constexpr uint64_t kDefaultMaxCycles = 5000000u;
constexpr uint32_t kLineBytes = 16u;
constexpr uint8_t kOpRead = 0x00u;
constexpr uint8_t kOpWrite = 0x01u;
constexpr uint8_t kOpLr = 0x02u;
constexpr uint8_t kOpSc = 0x03u;

struct Config {
  std::string elf_path;
  uint32_t seed = 0;
  uint64_t max_cycles = kDefaultMaxCycles;
  uint32_t exit_code = 1;
  std::string fixture;
};

struct TraceRecord {
  uint64_t cycle = 0;
  uint32_t pc = 0;
  uint32_t inst = 0;
  bool wen = false;
  uint8_t rd = 0;
  uint32_t wdata = 0;
  bool retired = true;
};

struct ServiceRecord {
  uint64_t cycle = 0;
  uint8_t hart = 0;
  uint8_t op = 0;
  uint32_t addr = 0;
  uint32_t data = 0;
  bool sc_success = false;
};

struct ExpectedStep {
  mcore::StepResult result;
  mcore::StepObservation obs;
};


struct RunStats {
  uint64_t cycles = 0;
  uint64_t commits = 0;
  uint64_t traps = 0;
  uint64_t svc_events = 0;
};

std::string hex8(uint32_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << std::setfill('0') << std::setw(8) << value;
  return out.str();
}

template <typename T>
void push_history(std::deque<T> *history, const T &record) {
  history->push_back(record);
  if (history->size() > 16u) history->pop_front();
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
    if (arg == "--elf" && i + 1 < argc) {
      config->elf_path = argv[++i];
    } else if (arg == "--seed" && i + 1 < argc) {
      uint64_t value = 0;
      if (!parse_u64(argv[++i], &value) || value > 0xffffffffu) return false;
      config->seed = static_cast<uint32_t>(value);
    } else if (arg == "--max-cycles" && i + 1 < argc) {
      if (!parse_u64(argv[++i], &config->max_cycles) || config->max_cycles == 0)
        return false;
    } else if (arg == "--sim-exit-code" && i + 1 < argc) {
      uint64_t value = 0;
      if (!parse_u64(argv[++i], &value) || value > 0xffffffffu) return false;
      config->exit_code = value;
#ifdef TEST_UART
    } else if (arg == "--uart-golden" && i + 1 < argc) {
      config->fixture = argv[++i];
#endif
    } else {
      return false;
    }
  }
  return !config->elf_path.empty();
}

class Simulation {
 public:
  explicit Simulation(const Config &config)
      : config_(config), mem_(nullptr, 1u),
        hart_(0) {
    std::string error;
    mcore::ElfImage image;
    if (!mcore::load_elf32(config_.elf_path, &mem_, &image, &error)) {
      throw std::runtime_error("ELF load failed: " + error);
    }
    if (image.entry != mcore::kBootBase) {
      throw std::runtime_error("SoC ELF entry must be boot address 0");
    }
    rng_.seed(config.seed);
    if (!config.fixture.empty()) {
      std::ifstream in(config.fixture, std::ios::binary);
      if (!in) throw std::runtime_error("cannot open " + config.fixture);
      expected_bytes_.assign(std::istreambuf_iterator<char>(in), {});
      if (expected_bytes_.empty()) throw std::runtime_error("empty UART fixture");
    }
    hart_.reset(image.entry);

    top_.clk = 0;
    top_.rst = 1;
    top_.ui_clk_ext = 0;
    top_.uart_rx = 1;
    top_.eval();
    preload_region(mcore::kBootBase, mcore::kBootSize, true);
    const uint64_t ddr_bytes = ddr_window_bytes();
    if (ddr_bytes > 0xffffffffu) {
      throw std::runtime_error("DDR-window preload size does not fit uint32_t");
    }
    preload_region(mcore::kDdrBase, static_cast<uint32_t>(ddr_bytes), false);
  }

  bool run(RunStats *stats) {
    for (unsigned i = 0; i < 4; ++i) tick();
    top_.rst = 0;

    for (cycle_ = 0; cycle_ < config_.max_cycles; ++cycle_) {
      // Hold RX high so the UART sees an idle line.
      top_.uart_rx = 1;
      top_.clk = 0;
      top_.eval();
#ifdef ISA_EXT_MONITOR
      isa_ext::sample(top_.rootp, cycle_);
#endif
#ifdef TEST_UART
      const unsigned clocks = top_.rootp->soc_single__DOT__P_UART_CLK_DIV;
      serial_.sample(top_.uart_tx, cycle_, clocks);
#define UART(F) top_.rootp->soc_single__DOT__g_uart__DOT__u_uart__DOT__##F
      status_.sample(cycle_, clocks, UART(sel) && !UART(ready), UART(addr), UART(wstrb));
#undef UART
#endif
      const auto *core = top_.rootp;
      counters_.sample(core->soc_single__DOT__u_core__DOT__x_advance &&
                       !core->soc_single__DOT__u_core__DOT__x_trap,
                       core->soc_single__DOT__u_core__DOT__pc_X, core->soc_single__DOT__u_core__DOT__inst_X,
                       cycle_, commits_, top_.commit_val);
      if (!observe_device()) return false;
      if (!check_structure()) return false;
      if (top_.sim_exit_val) {
        sim_exit_seen_ = true;
        sim_exit_code_ = top_.sim_exit_code;
      }
      // A device read can supply the address for the next cache access.
      if (top_.commit_val && !compare_commit()) return false;
      if (top_.svc_val && !compare_service()) return false;

      if (done_committed_) {
        if (!sim_exit_seen_) return fail("done store committed without sim_exit_val");
        if (sim_exit_code_ != config_.exit_code)
          return fail("program wrote failure code " + hex8(sim_exit_code_));
        if (!expected_commits_.empty())
          return fail("model service steps remain after done commit");
        if (svc_events_ != dc_responses_)
          return fail("D$ response/service totals differ at completion");
#ifdef TEST_UART
        auto *r = top_.rootp;
        if (serial_.busy() || r->soc_single__DOT__g_uart__DOT__u_uart__DOT__tx_busy ||
            !r->soc_single__DOT__g_uart__DOT__u_uart__DOT__txf_empty) {
          tick();
          continue;
        }
        if (!config_.fixture.empty() && serial_.bytes != expected_bytes_) return fail("serial TX mismatch");
#endif
        if (!status_.empty()) return fail("unmatched UART status request");
        if (top_.rootp->soc_single__DOT__led_gpio != led_) return fail("final LED state mismatch");
        if (!device_requests_.empty()) return fail("unretired device access");
        if (config_.seed && !delayed_) return fail("no memory response was delayed");
        compare_single_memory(top_.rootp,
                              top_.rootp->soc_single__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem, mem_);
        stats->cycles = cycle_;
        stats->commits = commits_;
        stats->traps = trap_steps_;
        stats->svc_events = svc_events_;
        return true;
      }
      tick();
    }
    return fail("maximum cycle count exceeded");
  }

 private:
  bool observe_device() {
    auto *r = top_.rootp;
    if (r->soc_single__DOT__pp_resp_val && r->soc_single__DOT__pp_resp_rdy) {
      if (device_requests_.empty() || device_requests_.back().complete)
        return fail("orphan device response");
      auto &req = device_requests_.back();
      req.complete = true;
      req.response = r->soc_single__DOT__pp_resp_rdata;
    }
    if (r->soc_single__DOT__pp_req_val && r->soc_single__DOT__pp_req_rdy) {
      device_requests_.push_back({mcore::kPeriphBase | r->soc_single__DOT__pp_req_addr,
                                  r->soc_single__DOT__pp_req_wdata, r->soc_single__DOT__pp_req_wstrb,
                                  bool(r->soc_single__DOT__pp_req_we), uint32_t(commits_),
                                  bool(r->soc_single__DOT__P_DDR_REAL && r->soc_single__DOT__calib_ok)});
    }
    return true;
  }

  // Delay the RAM's response-valid bit after it captures the line, before any receiver sees valid.
  void delay_response(bool accepted, CData &pending, unsigned &wait) {
    if (wait) {
      if (accepted || pending) throw std::runtime_error("RAM reused before delayed response");
      if (--wait == 0) pending = 1;
    } else if (accepted) {
      wait = rng_() % 8;
      if (wait) {
        if (!pending) throw std::runtime_error("RAM did not capture request");
        pending = 0;
        ++delayed_;
      }
    }
  }

  void tick() {
    auto *r = top_.rootp;
    bool boot = r->soc_single__DOT__boot_req_val && r->soc_single__DOT__boot_req_rdy;
    bool ddr = r->soc_single__DOT__dw_req_val && r->soc_single__DOT__dw_req_rdy;
    top_.clk = 1;
    top_.eval();
    if (!top_.rst && config_.seed) {
      delay_response(boot, r->soc_single__DOT__u_bootram__DOT__pend_r, waits_[0]);
      delay_response(ddr, r->soc_single__DOT__g_ddrwin__DOT__u_ddrwin__DOT__pend_r, waits_[1]);
    }
    top_.clk = 0;
    top_.eval();
  }

  uint64_t ddr_window_bytes() const {
    return static_cast<uint64_t>(
               top_.rootp->soc_single__DOT__DDR_LINES) *
           kLineBytes;
  }

  bool ddr_range_valid(uint32_t addr, uint32_t bytes) const {
    const uint64_t begin = addr;
    const uint64_t end = begin + bytes;
    const uint64_t window_begin = mcore::kDdrBase;
    const uint64_t window_end = window_begin + ddr_window_bytes();
    return begin >= window_begin && end <= window_end;
  }

  std::string ddr_bound_reason(const char *context, uint32_t addr) const {
    std::ostringstream reason;
    reason << "DDR-window " << context << " address out of range: addr="
           << hex8(addr) << " valid=[" << hex8(mcore::kDdrBase) << ", 0x"
           << std::hex << std::setfill('0') << std::setw(8)
           << (static_cast<uint64_t>(mcore::kDdrBase) + ddr_window_bytes())
           << ") DDR_LINES=" << std::dec
           << top_.rootp->soc_single__DOT__DDR_LINES;
    return reason.str();
  }

  void preload_region(uint32_t base, uint32_t size, bool boot) {
    if (!boot && !ddr_range_valid(base, size)) {
      throw std::runtime_error(ddr_bound_reason("preload", base));
    }
    std::vector<uint8_t> bytes;
    if (!mem_.read_bytes(base, base + size, &bytes)) {
      throw std::runtime_error("cannot read model preload region at " + hex8(base));
    }
    if ((bytes.size() & 15u) != 0) {
      throw std::runtime_error("preload region is not line sized");
    }
    for (size_t line = 0; line < bytes.size() / 16u; ++line) {
      auto &dst = boot
          ? top_.rootp->soc_single__DOT__u_bootram__DOT__mem[line]
          : top_.rootp->soc_single__DOT__g_ddrwin__DOT__u_ddrwin__DOT__mem[line];
      for (unsigned word = 0; word < 4; ++word) {
        const size_t off = line * 16u + word * 4u;
        dst[word] = static_cast<uint32_t>(bytes[off]) |
                    (static_cast<uint32_t>(bytes[off + 1u]) << 8u) |
                    (static_cast<uint32_t>(bytes[off + 2u]) << 16u) |
                    (static_cast<uint32_t>(bytes[off + 3u]) << 24u);
      }
    }
  }

  bool update_mem_port(const char *name, bool req_val, bool req_rdy,
                       bool resp_val, bool resp_rdy, unsigned *outstanding) {
    const bool req_fire = req_val && req_rdy;
    const bool resp_fire = resp_val && resp_rdy;
    if (req_fire && *outstanding != 0) {
      return fail(std::string(name) + " accepted a second memory-side request");
    }
    if (resp_fire && *outstanding == 0) {
      return fail(std::string(name) + " returned a response with no request");
    }
    if (resp_fire) --*outstanding;
    if (req_fire) ++*outstanding;
    if (*outstanding > 1u) {
      return fail(std::string(name) + " has more than one request outstanding");
    }
    return true;
  }

  bool check_structure() {
    auto *r = top_.rootp;
    if (!update_mem_port("I$", r->soc_single__DOT__ic_mem_req_val,
                         r->soc_single__DOT__ic_mem_req_rdy,
                         r->soc_single__DOT__ic_mem_resp_val,
                         r->soc_single__DOT__ic_mem_resp_rdy, &ic_outstanding_))
      return false;
    if (!update_mem_port("D$", r->soc_single__DOT__dcm_req_val,
                         r->soc_single__DOT__dcm_req_rdy,
                         r->soc_single__DOT__dcm_resp_val,
                         r->soc_single__DOT__dcm_resp_rdy, &dc_mem_outstanding_))
      return false;

    bool dc_req_fire = r->soc_single__DOT__dc_req_val &&
                       r->soc_single__DOT__dc_req_rdy;
    const bool dc_resp_fire = r->soc_single__DOT__dc_resp_val &&
                              r->soc_single__DOT__dc_resp_rdy;
    if (top_.svc_val) {
      if (!dc_transaction_active_)
        return fail("D-cache signaled service without an active request");
      if (dc_transaction_serviced_)
        return fail("D-cache signaled service twice for one request");
      dc_transaction_serviced_ = true;
      dc_transaction_op_ = top_.svc_op;
    }
    if (dc_resp_fire) {
      if (!dc_transaction_active_)
        return fail("D$ response completed without an active transaction");
      if (!dc_transaction_serviced_)
        return fail("D-cache finished a request without signaling service");
      const unsigned dc_state = top_.rootp->soc_single__DOT__u_dcache__DOT__state;
      if (dc_req_fire && !(dc_state == 10 /* W */ ||
                          (dc_state == 1 /* TC */ && dc_transaction_op_ == kOpRead)))
        return fail("D$ same-cycle turnover requires TC READ or W: state=" +
                    std::to_string(dc_state) +
                    " retiring_op=" + std::to_string(dc_transaction_op_));
      dc_transaction_active_ = false;
      ++dc_responses_;
    }
    if (dc_req_fire) {
      if (dc_transaction_active_)
        return fail("D$ accepted a second core-side transaction");
      dc_transaction_active_ = true;
      dc_transaction_serviced_ = false;
      dc_transaction_op_ = r->soc_single__DOT__dc_req_op;
    }
    return true;
  }

  bool next_model_step(ExpectedStep *step) {
    unsigned consecutive_traps = 0;
    while (true) {
      const bool sampled = counters_.prepare(hart_, mem_, commits_, top_.commit_wdata);
      step->result = hart_.step(mem_);
      step->obs = hart_.last_observation();
      if (sampled != (step->obs.retired && CounterReads::is_counter(step->obs.inst)))
        return fail("retired counter instruction differs from the one sampled in execute");
      const TraceRecord model{cycle_, step->obs.pc, step->obs.inst,
                              step->obs.rd_wen, step->obs.rd,
                              step->obs.wdata, step->obs.retired};
      push_history(&model_history_, model);
      if (!step->result.trapped) return true;
      ++trap_steps_;
      ++consecutive_traps;
      if (step->obs.retired || step->obs.rd_wen || step->obs.has_mem_op)
        return fail("model trap-step reported a retirement or side effect");
      if (consecutive_traps > 64u)
        return fail("more than 64 consecutive model trap-steps");
    }
  }

  bool expected_service(const ExpectedStep &step, ServiceRecord *event) {
    const auto &obs = step.obs;
    if (!step.result.retired || !obs.retired || !obs.has_mem_op)
      return fail("svc beat did not correspond to a retired model memory op");
    if (obs.mem_op.addr >= mcore::kPeriphBase)
      return fail("peripheral model access incorrectly appeared on svc");

    const uint32_t opcode = obs.inst & 0x7fu;
    event->cycle = cycle_;
    event->hart = 0;
    event->addr = obs.mem_op.addr & ~3u;
    event->sc_success = false;
    if (opcode == 0x03u) {
      event->op = kOpRead;
    } else if (opcode == 0x23u) {
      event->op = kOpWrite;
    } else if (opcode == 0x2fu) {
      const uint8_t funct5 = static_cast<uint8_t>((obs.inst >> 27) & 0x1fu);
      if (funct5 == 0x02u) event->op = kOpLr;
      else if (funct5 == 0x03u) {
        event->op = kOpSc;
        event->sc_success = obs.mem_op.is_store;
      } else {
        event->op = static_cast<uint8_t>(0x20u | funct5);
      }
    } else {
      return fail("svc model instruction was not load/store/atomic");
    }
    if (event->op == kOpSc && !event->sc_success) event->data = 0;
    else if (!mem_.peek32(event->addr, &event->data))
      return fail("cannot read model word for svc comparison");
    return true;
  }

  bool compare_service() {
    // Check the address before the RAM drops the high bits to form its line index.
    if ((top_.svc_addr >> 28) == 0x4u &&
        !ddr_range_valid(top_.svc_addr, sizeof(uint32_t))) {
      return fail(ddr_bound_reason("svc", top_.svc_addr));
    }
    ExpectedStep step;
    if (!next_model_step(&step)) return false;
    ServiceRecord expected;
    if (!expected_service(step, &expected)) return false;
    const ServiceRecord rtl{cycle_, static_cast<uint8_t>(top_.svc_hart),
                            static_cast<uint8_t>(top_.svc_op), top_.svc_addr,
                            top_.svc_data,
                            static_cast<bool>(top_.svc_sc_success)};
    push_history(&svc_history_, rtl);
    if (rtl.hart != expected.hart || rtl.op != expected.op ||
        rtl.addr != expected.addr || rtl.data != expected.data ||
        rtl.sc_success != expected.sc_success) {
      std::ostringstream reason;
      reason << "svc mismatch: RTL hart=" << static_cast<unsigned>(rtl.hart)
             << " op=0x" << std::hex << static_cast<unsigned>(rtl.op)
             << " addr=" << hex8(rtl.addr) << " data=" << hex8(rtl.data)
             << " sc_success=" << rtl.sc_success << "; model hart="
             << std::dec << static_cast<unsigned>(expected.hart) << " op=0x"
             << std::hex << static_cast<unsigned>(expected.op)
             << " addr=" << hex8(expected.addr)
             << " data=" << hex8(expected.data)
             << " sc_success=" << expected.sc_success;
      return fail(reason.str());
    }
    expected_commits_.push_back(step);
    ++svc_events_;
    return true;
  }

  bool compare_commit() {
    const TraceRecord rtl{cycle_, top_.commit_pc, top_.commit_inst,
                          static_cast<bool>(top_.commit_wen),
                          static_cast<uint8_t>(top_.commit_waddr),
                          top_.commit_wdata, true};
    push_history(&rtl_history_, rtl);

    ExpectedStep step;
    bool from_cache = !expected_commits_.empty();
    if (from_cache) {
      step = expected_commits_.front();
      expected_commits_.pop_front();
    } else if (!next_model_step(&step)) {
      return false;
    }
    const auto &result = step.result;
    const auto &obs = step.obs;
    if (obs.has_mem_op && !from_cache) {
      if (!mcore::periph_data_access_valid(obs.mem_op.addr, 1) || device_requests_.empty())
        return fail("memory retirement without a matching request");
      const auto req = device_requests_.front();
      device_requests_.pop_front();
      if (!req.complete) return fail("device access retired before response");
      const auto &op = obs.mem_op;
      if (req.addr != (op.addr & ~3u) || req.write != op.is_store) return
          fail("device address or operation");
      if (req.write) {
        if (req.mask != op.wstrb) return fail("device write strobe");
        for (unsigned i = 0; i < 4; ++i)
          if ((req.mask >> i & 1) && (((req.data ^ op.wdata) >> (8*i)) & 255))
            return fail("device write data");
        if (req.addr == mcore::kPeriphLed && (op.wstrb & 1)) led_ = op.wdata & 15;
      } else {
        uint32_t word = 0;
        if (req.addr == mcore::kPeriphVersion) word = mcore::kBuildVersion;
        if (req.addr == mcore::kPeriphNumCores) word = 1;
        if (req.addr == mcore::kPeriphSimExit) word = mem_.sim_exit_value();
        if (req.addr == mcore::kPeriphCtrlBase + 0x10) word = req.retired;
        if (req.addr == mcore::kPeriphLed) word = led_;
        if (req.addr == mcore::kPeriphCalibStatus) word = req.calibrated;
#ifdef TEST_UART
        if (req.addr == mcore::kPeriphUartStatus) word = status_.read();
#endif
        if (word != req.response) return fail("device read at " + hex8(req.addr) + " expected " +
                                               hex8(word) + " got " + hex8(req.response));
        step.obs.wdata = extract_load(obs.inst, op.addr, word);
        hart_.set_x(obs.rd, step.obs.wdata);
      }
    }
    counts_.retire(rtl.pc, rtl.inst, rtl.wdata);
    ++commits_;
    if (!result.retired || !obs.retired)
      return fail("model did not retire for RTL commit at pc=" + hex8(rtl.pc));

    if (rtl.pc != obs.pc || rtl.inst != obs.inst || rtl.wen != obs.rd_wen ||
        (rtl.wen && (rtl.rd != obs.rd ||
                     rtl.wdata != obs.wdata))) {
      std::ostringstream reason;
      reason << "commit mismatch: RTL pc=" << hex8(rtl.pc)
             << " inst=" << hex8(rtl.inst) << " wen=" << rtl.wen;
      if (rtl.wen) reason << " rd=x" << static_cast<unsigned>(rtl.rd)
                          << " wdata=" << hex8(rtl.wdata);
      reason << "; model pc=" << hex8(obs.pc) << " inst=" << hex8(obs.inst)
             << " wen=" << obs.rd_wen;
      if (obs.rd_wen) reason << " rd=x" << static_cast<unsigned>(obs.rd)
                             << " wdata=" << hex8(obs.wdata);
      return fail(reason.str());
    }
    if (obs.has_mem_op && obs.mem_op.is_store &&
        obs.mem_op.addr == mcore::kPeriphSimExit) {
      done_committed_ = true;
      if (!mem_.sim_exit_requested())
        return fail("exit store retired before the model saw SIM_EXIT");
      if (mem_.sim_exit_value() != config_.exit_code)
        return fail("model program wrote failure code " +
                    hex8(mem_.sim_exit_value()));
    }
    return true;
  }

  bool fail(const std::string &reason) {
    std::cerr << "DIVERGENCE: " << reason << '\n';
    std::cerr << "--- last " << rtl_history_.size() << " RTL records ---\n";
    for (const auto &r : rtl_history_) {
      std::cerr << "RTL cycle=" << r.cycle << " pc=" << hex8(r.pc)
                << " inst=" << hex8(r.inst) << " retired=" << r.retired
                << " wen=" << r.wen;
      if (r.wen) std::cerr << " rd=x" << static_cast<unsigned>(r.rd)
                           << " wdata=" << hex8(r.wdata);
      std::cerr << '\n';
    }
    std::cerr << "--- last " << model_history_.size() << " MODEL records ---\n";
    for (const auto &r : model_history_) {
      std::cerr << "MODEL cycle=" << r.cycle << " pc=" << hex8(r.pc)
                << " inst=" << hex8(r.inst) << " retired=" << r.retired
                << " wen=" << r.wen;
      if (r.wen) std::cerr << " rd=x" << static_cast<unsigned>(r.rd)
                           << " wdata=" << hex8(r.wdata);
      std::cerr << '\n';
    }
    std::cerr << "--- last " << svc_history_.size() << " SVC records ---\n";
    for (const auto &s : svc_history_) {
      std::cerr << "SVC cycle=" << s.cycle
                << " hart=" << static_cast<unsigned>(s.hart)
                << " op=0x" << std::hex << static_cast<unsigned>(s.op)
                << " addr=" << hex8(s.addr) << " data=" << hex8(s.data)
                << " sc_success=" << s.sc_success << std::dec << '\n';
    }
    std::cerr << "--- state svc_compared=" << svc_events_
              << " dc_responses=" << dc_responses_
              << " expected_commits=" << expected_commits_.size()
              << " ic_outstanding=" << ic_outstanding_
              << " dc_mem_outstanding=" << dc_mem_outstanding_ << " ---\n";
    return false;
  }

  Config config_;
  struct DeviceRequest {
    uint32_t addr, data, mask;
    bool write;
    uint32_t retired;
    bool calibrated;
    bool complete = false;
    uint32_t response = 0;
  };
  UartStatus status_;
  unsigned led_ = 0;
  std::deque<DeviceRequest> device_requests_;
  std::string expected_bytes_;
  SerialRx serial_;
  std::mt19937 rng_;
  unsigned waits_[2]{};
  unsigned delayed_ = 0;
  Vsoc_single top_;
  mcore::DirectMem mem_;
  mcore::Hart hart_;
  std::deque<ExpectedStep> expected_commits_;
  std::deque<TraceRecord> rtl_history_;
  std::deque<TraceRecord> model_history_;
  std::deque<ServiceRecord> svc_history_;
  CounterReads counters_;
  uint64_t cycle_ = 0;
  InstructionCounts counts_;
  uint64_t commits_ = 0;
  uint64_t trap_steps_ = 0;
  uint64_t svc_events_ = 0;
  uint64_t dc_responses_ = 0;
  unsigned ic_outstanding_ = 0;
  unsigned dc_mem_outstanding_ = 0;
  bool dc_transaction_active_ = false;
  bool dc_transaction_serviced_ = false;
  uint8_t dc_transaction_op_ = 0;
  bool sim_exit_seen_ = false;
  uint32_t sim_exit_code_ = 0;
  bool done_committed_ = false;
};

}  // namespace

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  Config config;
  if (!parse_args(argc, argv, &config)) {
    std::cerr << "invalid arguments for the one-core chip test\n";
    return 2;
  }
  try {
    Simulation sim(config);
    RunStats stats;
    if (!sim.run(&stats)) return 1;
    std::cout << "cycles=" << stats.cycles << " commits=" << stats.commits
              << " traps=" << stats.traps << " cache services=" << stats.svc_events << '\n';
    return 0;
  } catch (const std::exception &exception) {
    std::cerr << "error: " << exception.what() << '\n';
    return 2;
  }
}
