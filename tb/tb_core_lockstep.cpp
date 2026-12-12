// Compare the core with a model that has its own copy of memory.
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
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "Vcore.h"
#include "hart.h"
#include "interrupt_check.h"
#include "mem.h"
#include "counter_reads.h"
#include "Vcore___024root.h"

#ifdef ISA_EXT_MONITOR
#include "isa_ext_monitor.h"
#endif

namespace {

constexpr uint32_t kDoneAddr = mcore::kPeriphSimExit;
constexpr uint32_t kPoisonData = 0xDEADBEEFu;
constexpr uint64_t kDefaultMaxCycles = 2000000u;

// Reading a trigger makes a simulated second hart access the chosen word.
// This lets the test change memory while the core holds a reservation.
constexpr uint32_t kInjectTarget = mcore::kPeriphBase + 0xF00u;
constexpr uint32_t kInjectData = mcore::kPeriphBase + 0xF04u;
constexpr uint32_t kInjectStore = mcore::kPeriphBase + 0xF10u;
constexpr uint32_t kInjectAmoAdd = mcore::kPeriphBase + 0xF14u;
constexpr uint32_t kInjectLr = mcore::kPeriphBase + 0xF18u;
constexpr uint32_t kInjectScSuccess = mcore::kPeriphBase + 0xF1Cu;
constexpr uint32_t kInjectScFail = mcore::kPeriphBase + 0xF20u;

// The interrupts.S test port accepts a raw mip mask or arms one of these timed changes.
constexpr uint32_t kInterruptPort = mcore::kPeriphBase + 0xf40;
enum Stimulus : unsigned { Idle, PulseLoad, PulseDivide, RaisePriority, AfterLr, AcrossReturn, SampleMip };

constexpr uint8_t kOpRead = 0x00u;
constexpr uint8_t kOpWrite = 0x01u;
constexpr uint8_t kOpLr = 0x02u;
constexpr uint8_t kOpSc = 0x03u;

struct Config {
  std::string bin_path;
  bool bad_mtvec = false;
  bool random_irqs = false;
  bool random_latency = false;
  unsigned fixed_latency = 1;
  uint32_t seed = 1;
  uint32_t hart_id = 0;
};

struct StoreEvent {
  uint64_t cycle = 0;
  uint32_t addr = 0;
  uint32_t wdata = 0;
  uint8_t wstrb = 0;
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

struct PortState {
  bool pending = false;
  bool resp_valid = false;
  unsigned remaining = 0;
  uint32_t response_data = 0;
  bool response_sc_fail = false;
};


class ResponderMem {
 public:
  explicit ResponderMem(const std::vector<uint8_t> &image)
      : boot_(mcore::kBootSize, 0), ddr_(mcore::kDdrSize, 0) {
    std::copy(image.begin(), image.end(), boot_.begin());
  }

  bool executable_word(uint32_t addr) const {
    return mcore::in_range(addr, mcore::kBootBase, mcore::kBootSize, 4u) ||
           mcore::in_range(addr, mcore::kDdrBase, mcore::kDdrSize, 4u);
  }

  bool data_word(uint32_t addr) const {
    return executable_word(addr) ||
           mcore::in_range(addr, mcore::kPeriphBase, mcore::kPeriphSize, 4u);
  }

  bool atomic_word(uint32_t addr) const {
    return mcore::in_range(addr, mcore::kBootBase, mcore::kBootSize, 4u) ||
           mcore::in_range(addr, mcore::kDdrBase, mcore::kDdrSize, 4u);
  }

  uint32_t read_word(uint32_t addr) const {
    if (mcore::in_range(addr, mcore::kBootBase, mcore::kBootSize, 4u)) {
      const uint32_t offset = addr - mcore::kBootBase;
      return static_cast<uint32_t>(boot_[offset]) |
             (static_cast<uint32_t>(boot_[offset + 1u]) << 8u) |
             (static_cast<uint32_t>(boot_[offset + 2u]) << 16u) |
             (static_cast<uint32_t>(boot_[offset + 3u]) << 24u);
    }
    if (mcore::in_range(addr, mcore::kDdrBase, mcore::kDdrSize, 4u)) {
      uint32_t word = 0;
      for (unsigned lane = 0; lane < 4; ++lane) {
        word |= uint32_t(ddr_[addr - mcore::kDdrBase + lane]) << (8 * lane);
      }
      return word;
    }
    if (addr == kDoneAddr) {
      return done_value_;
    }
    return 0;
  }

  void apply_write(uint32_t addr, uint32_t data, uint8_t wstrb) {
    if (mcore::in_range(addr, mcore::kBootBase, mcore::kBootSize, 4u)) {
      const uint32_t offset = addr - mcore::kBootBase;
      for (unsigned lane = 0; lane < 4; ++lane) {
        if ((wstrb & (1u << lane)) != 0) {
          boot_[offset + lane] = static_cast<uint8_t>(data >> (8u * lane));
        }
      }
      return;
    }
    if (mcore::in_range(addr, mcore::kDdrBase, mcore::kDdrSize, 4u)) {
      for (unsigned lane = 0; lane < 4; ++lane) {
        if ((wstrb & (1u << lane)) != 0) {
          ddr_[addr - mcore::kDdrBase + lane] = static_cast<uint8_t>(data >> (8u * lane));
        }
      }
      return;
    }
    if (addr == kDoneAddr) {
      for (unsigned lane = 0; lane < 4; ++lane) {
        if ((wstrb & (1u << lane)) != 0) {
          const uint32_t mask = 0xffu << (8u * lane);
          done_value_ = (done_value_ & ~mask) | (data & mask);
        }
      }
      done_seen_ = true;
    }
    // Other periph-page writes are ignored, matching the fixed SoC map.
  }

  bool poke_word(uint32_t addr, uint32_t value) {
    if (!atomic_word(addr) || (addr & 3u) != 0) return false;
    apply_write(addr, value, 0xFu);
    return true;
  }

  void arm_reservation(unsigned hart, uint32_t addr) {
    if (hart >= reservations_.size()) {
      throw std::runtime_error("reservation belongs to an invalid hart");
    }
    reservations_[hart] = {true, mcore::line_addr(addr)};
  }

  bool sc(unsigned hart, uint32_t addr, uint32_t value) {
    if (hart >= reservations_.size()) {
      throw std::runtime_error("SC hart out of range");
    }
    const uint32_t line = mcore::line_addr(addr);
    const bool success = reservations_[hart].valid &&
                         reservations_[hart].line == line;
    reservations_[hart].valid = false;
    if (success) {
      if (!poke_word(addr, value)) {
        throw std::runtime_error("SC poke outside atomic RAM");
      }
      invalidate_others(hart, line);
    }
    return success;
  }

  uint32_t amo(unsigned hart, uint32_t addr, uint8_t funct5,
               uint32_t operand) {
    if (hart >= reservations_.size() || !atomic_word(addr) || (addr & 3u)) {
      throw std::runtime_error("AMO outside atomic RAM");
    }
    const uint32_t old = read_word(addr);
    const uint32_t next = amo_result(funct5, old, operand);
    if (!poke_word(addr, next)) {
      throw std::runtime_error("AMO poke outside atomic RAM");
    }
    invalidate_others(hart, mcore::line_addr(addr));
    return old;
  }

  void store(unsigned hart, uint32_t addr, uint32_t value, uint8_t wstrb) {
    if (hart >= reservations_.size() || !atomic_word(addr) || (addr & 3u)) {
      throw std::runtime_error("store outside atomic RAM");
    }
    apply_write(addr, value, wstrb);
    invalidate_others(hart, mcore::line_addr(addr));
  }

  static uint32_t amo_result(uint8_t funct5, uint32_t old,
                             uint32_t operand) {
    switch (funct5) {
      case 0x00u: return old + operand;
      case 0x01u: return operand;
      case 0x04u: return old ^ operand;
      case 0x08u: return old | operand;
      case 0x0Cu: return old & operand;
      case 0x10u:
        return static_cast<int32_t>(old) < static_cast<int32_t>(operand)
                   ? old : operand;
      case 0x14u:
        return static_cast<int32_t>(old) > static_cast<int32_t>(operand)
                   ? old : operand;
      case 0x18u: return old < operand ? old : operand;
      case 0x1Cu: return old > operand ? old : operand;
      default: throw std::runtime_error("unknown AMO funct5");
    }
  }

  bool matches(const mcore::DirectMem &model) const {
    return boot_ == model.boot_bytes() && ddr_ == model.ddr_bytes();
  }

  bool done_seen() const { return done_seen_; }
  uint32_t done_value() const { return done_value_; }

 private:
  void invalidate_others(unsigned hart, uint32_t line) {
    for (unsigned i = 0; i < reservations_.size(); ++i) {
      if (i != hart && reservations_[i].valid &&
          reservations_[i].line == line) {
        reservations_[i].valid = false;
      }
    }
  }

  std::vector<uint8_t> boot_;
  std::vector<uint8_t> ddr_;
  std::array<mcore::Reservation, mcore::kMaxHarts> reservations_{};
  bool done_seen_ = false;
  uint32_t done_value_ = 0;
};

uint32_t lane_mask(uint8_t wstrb) {
  uint32_t mask = 0;
  for (unsigned lane = 0; lane < 4; ++lane) {
    if ((wstrb & (1u << lane)) != 0) {
      mask |= 0xffu << (8u * lane);
    }
  }
  return mask;
}

std::string hex8(uint32_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << std::setfill('0') << std::setw(8) << value;
  return out.str();
}

void push_history(std::deque<TraceRecord> *history, const TraceRecord &record) {
  history->push_back(record);
  if (history->size() > 16u) {
    history->pop_front();
  }
}

void print_history(const char *name, const std::deque<TraceRecord> &history) {
  std::cerr << "--- last " << history.size() << " " << name << " records ---\n";
  for (const TraceRecord &record : history) {
    std::cerr << name << " cycle=" << record.cycle << " pc=" << hex8(record.pc)
              << " inst=" << hex8(record.inst) << " retired=" << record.retired
              << " wen=" << record.wen;
    if (record.wen) {
      std::cerr << " rd=x" << static_cast<unsigned>(record.rd)
                << " wdata=" << hex8(record.wdata);
    }
    std::cerr << '\n';
  }
}

void divergence_dump(const std::string &reason,
                     const std::deque<TraceRecord> &rtl_history,
                     const std::deque<TraceRecord> &model_history,
                     const std::deque<StoreEvent> &stores) {
  std::cerr << "DIVERGENCE: " << reason << '\n';
  print_history("RTL", rtl_history);
  print_history("MODEL", model_history);
  std::cerr << "--- pending RTL stores: " << stores.size() << " ---\n";
  for (const StoreEvent &store : stores) {
    std::cerr << "STORE cycle=" << store.cycle << " addr=" << hex8(store.addr)
              << " wdata=" << hex8(store.wdata) << " wstrb=0x" << std::hex
              << static_cast<unsigned>(store.wstrb) << std::dec << '\n';
  }
}

bool parse_u64(const char *text, uint64_t *value) {
  char *end = nullptr;
  const unsigned long long parsed = std::strtoull(text, &end, 0);
  if (end == text || *end != '\0') {
    return false;
  }
  *value = static_cast<uint64_t>(parsed);
  return true;
}

bool parse_args(int argc, char **argv, Config *config) {
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--bin" && i + 1 < argc) {
      config->bin_path = argv[++i];
    } else if (arg == "--fixed-latency" && i + 1 < argc) {
      uint64_t value = 0;
      if (!parse_u64(argv[++i], &value) || value == 0 || value > 1000) return false;
      config->random_latency = false;
      config->fixed_latency = static_cast<unsigned>(value);
    } else if (arg == "--random-irqs") {
      config->random_irqs = true;
    } else if (arg == "--bad-mtvec") {
      config->bad_mtvec = true;
    } else if (arg == "--random") {
      config->random_latency = true;
    } else if (arg == "--seed" && i + 1 < argc) {
      uint64_t value = 0;
      if (!parse_u64(argv[++i], &value) || value > 0xffffffffu) return false;
      config->seed = static_cast<uint32_t>(value);
    } else if (arg == "--hart-id" && i + 1 < argc) {
      uint64_t value = 0;
      if (!parse_u64(argv[++i], &value) || value >= mcore::kMaxHarts) return false;
      config->hart_id = static_cast<uint32_t>(value);
    } else {
      return false;
    }
  }
  return !config->bin_path.empty();
}

bool load_binary(const std::string &path, std::vector<uint8_t> *bytes,
                 std::string *error) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    *error = "cannot open binary: " + path;
    return false;
  }
  input.seekg(0, std::ios::end);
  const std::streamoff length = input.tellg();
  input.seekg(0, std::ios::beg);
  if (length <= 0 || static_cast<uint64_t>(length) > mcore::kBootSize) {
    *error = "binary must be nonempty and fit the model's 16 KiB boot RAM";
    return false;
  }
  bytes->resize(static_cast<size_t>(length));
  input.read(reinterpret_cast<char *>(bytes->data()), length);
  if (!input) {
    *error = "failed to read binary: " + path;
    return false;
  }
  return true;
}

class Simulation {
 public:
  Simulation(const Config &config, const std::vector<uint8_t> &image)
      : config_(config), responder_(image), hart_(config.hart_id),
        rng_(config.seed) {
    std::string error;
    if (!direct_mem_.write_image(0, image, &error)) {
      throw std::runtime_error(error);
    }
    hart_.reset(0);
  }

  int run() {
    top_.clk = 0;
    top_.rst = 1;
    top_.imem_req_rdy = 0;
    top_.imem_resp_val = 0;
    top_.imem_resp_data = kPoisonData;
    top_.dmem_req_rdy = 0;
    top_.dmem_resp_val = 0;
    top_.dmem_resp_data = 0xa5a5a5a5u;
    top_.dmem_resp_sc_fail = 1;
    top_.eval();
    for (unsigned i = 0; i < 4; ++i) {
      top_.clk = 1;
      top_.eval();
      top_.clk = 0;
      top_.eval();
    }
    top_.rst = 0;

    unsigned vector_traps = 0;
    for (cycle_ = 0; cycle_ < kDefaultMaxCycles; ++cycle_) {
      drive_inputs();
      top_.eval();
      drive_interrupts();
      top_.eval();
#ifdef ISA_EXT_MONITOR
      isa_ext::sample(top_.rootp, cycle_);
#endif

      const auto *core = top_.rootp;
      counters_.sample(core->core__DOT__x_advance && !core->core__DOT__x_trap,
                       core->core__DOT__pc_X, core->core__DOT__inst_X, cycle_, commits_, top_.commit_val);
#define F(n) core->core__DOT__##n
      unsigned previous_entries = interrupts_.entries;
      SAMPLE_INTERRUPTS(interrupts_, hart_, direct_mem_, levels_, F);
#undef F
      if (interrupts_.entries != previous_entries && !config_.random_irqs) {
        if (mode_ == AcrossReturn) mode_ = 0;
        else levels_ = 0;
      }
      const bool imem_resp_fire = imem_.resp_valid && top_.imem_resp_rdy;
      const bool dmem_resp_fire = dmem_.resp_valid && top_.dmem_resp_rdy;
      const bool imem_req_fire = top_.imem_req_val && top_.imem_req_rdy;
      const bool dmem_req_fire = top_.dmem_req_val && top_.dmem_req_rdy;

      const bool imem_offer_stalled =
          top_.imem_req_val && !top_.imem_req_rdy;
      if (imem_offer_stalled && imem_offer_stalled_last_cycle_ &&
          top_.imem_req_addr != stalled_imem_addr_) {
        return fail("instruction address changed while the request was stalled");
      }
      if (imem_offer_stalled) {
        if (imem_offer_stalled_last_cycle_) {
          saw_multicycle_imem_backpressure_ = true;
        }
        stalled_imem_addr_ = top_.imem_req_addr;
      }
      imem_offer_stalled_last_cycle_ = imem_offer_stalled;

      if (top_.imem_req_val && imem_.pending && !imem_resp_fire) {
        return fail("imem issued a second request while one was outstanding");
      }
      if (top_.dmem_req_val && dmem_.pending && !dmem_resp_fire) {
        return fail("dmem issued a second request while one was outstanding");
      }
      if (imem_req_fire && (top_.imem_req_addr & 3u) != 0) {
        return fail("imem request was not word aligned");
      }
      if (dmem_req_fire && (top_.dmem_req_addr & 3u) != 0) {
        return fail("dmem request was not word aligned");
      }
      if (imem_req_fire && !responder_.executable_word(top_.imem_req_addr)) {
        return fail("imem request reached responder outside executable memory");
      }
      if (dmem_req_fire && !responder_.data_word(top_.dmem_req_addr)) {
        return fail("dmem request reached responder outside mapped memory");
      }

      if (config_.bad_mtvec && core->core__DOT__x_trap_take) {
        if (vector_traps == 0) {
          if (core->core__DOT__x_trap_cause != 11) return fail("expected ecall");
        } else if (core->core__DOT__pc_X != 0x50000000 || core->core__DOT__x_trap_cause != 1) {
          return fail("expected instruction access fault at mtvec");
        }
        if (++vector_traps == 3) return 0;
      }

      if (top_.commit_val) {
        const int status = compare_commit();
        if (status != 0) return status;
        if (done_committed_) {
          if (done_value_ != 1u) {
            return fail("program wrote failure code " + hex8(done_value_));
          }
          if (commits_ == 0) return fail("done store observed without a retirement");
          if (!requests_.empty()) return fail("unmatched data request at exit");
          if (config_.random_irqs && (!interrupts_.entries || interrupts_.entries != hart_.x(17)))
            return fail("random handler count differs from predicted entries");
          if (!stores_.empty()) return fail("unmatched RTL stores remain after done commit");
          if (!responder_.matches(direct_mem_)) return fail("final RAM differs from model");
          if (config_.random_latency && !saw_multicycle_imem_backpressure_) {
            return fail("random mode did not exercise multi-cycle imem backpressure");
          }
          std::cout << "PASS program=" << config_.bin_path
                    << " config=" << (config_.random_latency ? "random" : "fixed-")
                    << (config_.random_latency ? "" : std::to_string(config_.fixed_latency))
                    << " seed=" << config_.seed << " cycles=" << cycle_
                    << " interrupts=" << interrupts_.entries << " commits=" << commits_
                    << " traps=" << trap_steps_ << '\n';
          return 0;
        }
      }

      const uint32_t imem_addr = top_.imem_req_addr;
      const uint32_t dmem_addr = top_.dmem_req_addr;
      const uint32_t dmem_wdata = top_.dmem_req_wdata;
      const uint8_t dmem_wstrb = top_.dmem_req_wstrb;
      const uint8_t dmem_op = top_.dmem_req_op;

      top_.clk = 1;
      top_.eval();

      advance_port(&imem_, imem_resp_fire, imem_req_fire,
                   responder_.read_word(imem_addr), false);
      uint32_t dmem_response = 0;
      bool dmem_sc_fail = false;
      if (dmem_req_fire) {
        try {
          service_dmem(dmem_op, dmem_addr, dmem_wdata, dmem_wstrb,
                       &dmem_response, &dmem_sc_fail);
        } catch (const std::exception &exception) {
          return fail(exception.what());
        }
      }
      advance_port(&dmem_, dmem_resp_fire, dmem_req_fire, dmem_response,
                   dmem_sc_fail);

      top_.clk = 0;
      top_.eval();
    }
    return fail("maximum cycle count exceeded");
  }

 private:
  unsigned response_latency() {
    if (!config_.random_latency) return config_.fixed_latency;
    return std::uniform_int_distribution<unsigned>(1, 8)(rng_);
  }

  bool request_ready(unsigned *backpressure_remaining,
                     bool *initial_window_started) {
    if (!config_.random_latency) return true;
    if (*backpressure_remaining != 0) {
      --*backpressure_remaining;
      return false;
    }
    // Stall the first request for several clocks so every seed tests a held request.
    // After that, start a two- to four-cycle stall one time in four.
    if (!*initial_window_started ||
        std::uniform_int_distribution<unsigned>(0, 3)(rng_) == 0) {
      *initial_window_started = true;
      *backpressure_remaining =
          std::uniform_int_distribution<unsigned>(1, 3)(rng_);
      return false;
    }
    return true;
  }

  void drive_interrupts() {
    const auto *r = top_.rootp;
#define F(n) r->core__DOT__##n
    if (config_.random_irqs && rng_() % 23 == 0)
      levels_ = rng_() % 4 == 0 ? (rng_() & 0x888) : 0;
    // Hold D before the load leaves X, so only M can keep the core out of the handler.
    if ((mode_ == PulseLoad || mode_ == RaisePriority) && F(val_X) && (F(inst_X) & 127) == 3)
      levels_ = 128;
    if (mode_ >= PulseLoad && mode_ <= RaisePriority && F(val_D)) {
      bool load = F(val_M) && (F(inst_M) & 127) == 3 && dmem_.pending && !dmem_.resp_valid;
      bool busy = mode_ == PulseDivide ? F(val_X) && F(md_X) : load;
      if (busy) {
        if (load && !F(val_X) && !F(val_W)) saw_load_alone_ = true;
        levels_ = 128;
        if (++pulse_ == 3) {
          levels_ = mode_ == RaisePriority ? 0x880 : 0;
          mode_ = 0;
        }
      }
    }
    if (mode_ == AfterLr && F(val_X) && F(lr_X)) {
      levels_ = 8;
      mode_ = 0;
    }
    if (mode_ == SampleMip && F(x_advance) && (F(inst_X) >> 20) == 0x344) {
      const unsigned samples[] = {0, 0x880, 0x880, 8};
      levels_ = samples[pulse_++];
      if (pulse_ == 4) mode_ = 0;
    }
    if (top_.dmem_req_val && top_.dmem_req_op == kOpWrite && top_.dmem_req_addr == kInterruptPort &&
        top_.dmem_req_wdata == AcrossReturn) levels_ = 8;
#undef F
    top_.soft_irq = !!(levels_ & 8);
    top_.timer_irq = !!(levels_ & 128);
    top_.ext_irq = !!(levels_ & 2048);
  }

  void drive_inputs() {
    top_.imem_req_rdy = request_ready(&imem_backpressure_remaining_,
                                      &imem_initial_window_started_);
    top_.dmem_req_rdy = request_ready(&dmem_backpressure_remaining_,
                                      &dmem_initial_window_started_);
    top_.imem_resp_val = imem_.resp_valid;
    top_.imem_resp_data = imem_.resp_valid ? imem_.response_data
        : (kPoisonData ^ uint32_t(cycle_ * 0x9e3779b9u));
    top_.dmem_resp_val = dmem_.resp_valid;
    top_.dmem_resp_data = dmem_.resp_valid ? dmem_.response_data
        : (0xa5a5a5a5u ^ uint32_t(cycle_ * 0x7f4a7c15u));
    top_.dmem_resp_sc_fail =
        dmem_.resp_valid ? dmem_.response_sc_fail : bool((cycle_ & 1u) == 0);
  }

  void advance_port(PortState *port, bool resp_fire, bool req_fire,
                    uint32_t response_data, bool response_sc_fail) {
    if (resp_fire) {
      port->pending = false;
      port->resp_valid = false;
    } else if (port->pending && !port->resp_valid && port->remaining != 0) {
      --port->remaining;
      if (port->remaining == 0) port->resp_valid = true;
    }

    if (req_fire) {
      unsigned latency = response_latency();
      if (port == &dmem_ && (mode_ == PulseLoad || mode_ == RaisePriority)) latency = 24;
#ifdef ISA_EXT_MONITOR
      // Delay the data reply so fetch can run ahead in the bit-operation tests.
      if (port == &dmem_ && std::getenv("ISA_EXT_SLOW_DATA")) latency = 9;
#endif
      port->pending = true;
      port->remaining = latency - 1u;
      port->resp_valid = latency == 1u;
      port->response_data = response_data;
      port->response_sc_fail = response_sc_fail;
    }
  }

  void service_dmem(uint8_t op, uint32_t addr, uint32_t wdata,
                    uint8_t wstrb, uint32_t *response, bool *sc_fail) {
    *response = 0;
    *sc_fail = false;
    requests_.push_back({op, addr});
    if (op == kOpWrite && addr == kInterruptPort) {
      if (wdata == SampleMip && !saw_load_alone_)
        throw std::runtime_error("FAIL no interrupt held with only the slow load in M");
      if (mode_ && mode_ != AcrossReturn) throw std::runtime_error("FAIL timed interrupt did not run");
      mode_ = wdata <= SampleMip ? wdata : Idle;
      pulse_ = 0;
      levels_ = mode_ == AcrossReturn ? 8 : wdata & 0x888;
    }
    if (op == kOpRead) {
      if (addr == kInjectStore || addr == kInjectAmoAdd ||
          addr == kInjectLr || addr == kInjectScSuccess ||
          addr == kInjectScFail) {
        inject_phantom(addr);
      }
      *response = responder_.read_word(addr);
      return;
    }
    if (op == kOpWrite) {
      if (wstrb == 0) throw std::runtime_error("dmem WRITE had zero wstrb");
      const uint32_t masked = wdata & lane_mask(wstrb);
      stores_.push_back({cycle_, addr, masked, wstrb});
      if (addr == kInjectTarget || addr == kInjectData) {
        if (wstrb != 0xFu) {
          throw std::runtime_error("second-hart control register received a partial write");
        }
        if (addr == kInjectTarget) inject_target_ = wdata;
        else inject_data_ = wdata;
        responder_.apply_write(addr, wdata, wstrb);
      } else if (responder_.atomic_word(addr)) {
        responder_.store(config_.hart_id, addr, wdata, wstrb);
      } else {
        responder_.apply_write(addr, wdata, wstrb);
      }
      if (addr == kDoneAddr && wstrb == 0xFu) {
        done_issued_ = true;
        done_value_ = responder_.done_value();
      }
      return;
    }
    if (op == kOpLr) {
      require_atomic_request("LR", addr, wstrb);
      responder_.arm_reservation(config_.hart_id, addr);
      *response = responder_.read_word(addr);
      return;
    }
    if (op == kOpSc) {
      require_atomic_request("SC", addr, wstrb);
      const bool success = responder_.sc(config_.hart_id, addr, wdata);
      *sc_fail = !success;
      *response = success ? 0u : 1u;
      if (success) stores_.push_back({cycle_, addr, wdata, 0xFu});
      return;
    }
    if ((op & 0x20u) != 0) {
      require_atomic_request("AMO", addr, wstrb);
      const uint32_t old = responder_.amo(config_.hart_id, addr,
                                          op & 0x1Fu, wdata);
      const uint32_t next = ResponderMem::amo_result(op & 0x1Fu, old, wdata);
      stores_.push_back({cycle_, addr, next, 0xFu});
      *response = old;
      return;
    }
    throw std::runtime_error("unknown dmem op " + hex8(op));
  }

  void require_atomic_request(const char *name, uint32_t addr,
                              uint8_t wstrb) const {
    if (!responder_.atomic_word(addr) || (addr & 3u) != 0) {
      throw std::runtime_error(std::string(name) +
                               " reached responder outside atomic RAM");
    }
    const uint8_t expected = std::string(name) == "LR" ? 0u : 0xFu;
    if (wstrb != expected) {
      throw std::runtime_error(std::string(name) + " had bad wstrb");
    }
  }

  void inject_phantom(uint32_t trigger) {
    constexpr unsigned kPhantomHart = 1;
    if ((inject_target_ & 3u) != 0 ||
        !responder_.atomic_word(inject_target_) ||
        !direct_mem_.mapped(inject_target_, 4u)) {
      throw std::runtime_error("second hart's address is outside atomic RAM: " +
                               hex8(inject_target_));
    }
    uint32_t rtl_before = responder_.read_word(inject_target_);
    uint32_t model_before = 0;
    if (!direct_mem_.peek32(inject_target_, &model_before)) {
      throw std::runtime_error("cannot read the second hart's word in model memory");
    }
    if (rtl_before != model_before) {
      throw std::runtime_error("memory copies differ before the second hart accesses the word: RTL=" +
                               hex8(rtl_before) + " model=" +
                               hex8(model_before));
    }

    if (trigger == kInjectStore) {
      responder_.store(kPhantomHart, inject_target_, inject_data_, 0xFu);
      const mcore::StoreResult result = direct_mem_.store(
          kPhantomHart, inject_target_, mcore::MemSize::Word, inject_data_);
      if (!result.ok) throw std::runtime_error("second hart's store failed in model memory");
    } else if (trigger == kInjectAmoAdd) {
      const uint32_t rtl_old = responder_.amo(
          kPhantomHart, inject_target_, 0x00u, inject_data_);
      const mcore::MemResult result = direct_mem_.amo(
          kPhantomHart, inject_target_, mcore::AmoOp::Add, inject_data_);
      if (!result.ok || result.value != rtl_old) {
        throw std::runtime_error("phantom AMO result mismatch");
      }
    } else if (trigger == kInjectLr) {
      responder_.arm_reservation(kPhantomHart, inject_target_);
      const mcore::MemResult result = direct_mem_.lr(kPhantomHart, inject_target_);
      if (!result.ok || result.value != rtl_before) {
        throw std::runtime_error("phantom LR result mismatch");
      }
    } else {
      const bool expect_success = trigger == kInjectScSuccess;
      const bool rtl_success = responder_.sc(
          kPhantomHart, inject_target_, inject_data_);
      const mcore::MemResult result = direct_mem_.sc(
          kPhantomHart, inject_target_, inject_data_);
      const bool model_success = result.ok && result.value == 0;
      if (!result.ok || rtl_success != model_success ||
          rtl_success != expect_success) {
        throw std::runtime_error(
            std::string("phantom SC expected ") +
            (expect_success ? "success" : "failure") + " but RTL=" +
            (rtl_success ? "success" : "failure") + " model=" +
            (model_success ? "success" : "failure"));
      }
    }

    const uint32_t rtl_after = responder_.read_word(inject_target_);
    uint32_t model_after = 0;
    if (!direct_mem_.peek32(inject_target_, &model_after) ||
        rtl_after != model_after) {
      throw std::runtime_error("memory copies differ after the second hart accesses the word");
    }
  }

  int compare_commit() {
    const TraceRecord rtl{cycle_, top_.commit_pc, top_.commit_inst,
                          static_cast<bool>(top_.commit_wen),
                          static_cast<uint8_t>(top_.commit_waddr),
                          top_.commit_wdata, true};
    push_history(&rtl_history_, rtl);

    mcore::StepResult result;
    mcore::StepObservation obs;
    unsigned trap_steps = 0;
    do {
      const bool sampled = counters_.prepare(hart_, direct_mem_, commits_, top_.commit_wdata);
      result = hart_.execute(direct_mem_, interrupts_.execute_levels(hart_));
      obs = hart_.last_observation();
      if (sampled != (obs.retired && CounterReads::is_counter(obs.inst)))
        return fail("retired counter instruction differs from the one sampled in execute");
      const TraceRecord model{cycle_, obs.pc, obs.inst, obs.rd_wen, obs.rd,
                              obs.wdata, obs.retired};
      push_history(&model_history_, model);
      if (result.trapped) {
        ++trap_steps_;
        ++trap_steps;
        if (obs.retired || obs.rd_wen || obs.has_mem_op) {
          return fail("model trap-step reported a retirement or side effect");
        }
        if (trap_steps > 64u) {
          return fail("more than 64 consecutive model trap-steps before an RTL commit");
        }
      }
    } while (result.trapped);
    counts_.retire(rtl.pc, rtl.inst, rtl.wdata);
    ++commits_;

    if (!result.retired || !obs.retired) {
      std::ostringstream reason;
      reason << "model did not retire for RTL commit at pc=" << hex8(rtl.pc);
      if (result.trapped) {
        reason << " (trap cause=" << static_cast<uint32_t>(result.cause) << ')';
      }
      return fail(reason.str());
    }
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

    if (obs.has_mem_op) {
      unsigned opcode = obs.inst & 127;
      unsigned op = opcode == 3 ? kOpRead : kOpWrite;
      if (opcode == 0x2f) {
        unsigned func = obs.inst >> 27;
        op = func == 2 || func == 3 ? func : 0x20 | func;
      }
      if (requests_.empty() || requests_.front() != std::make_pair(op, obs.mem_op.addr & ~3u))
        return fail("memory operation differs from accepted data request");
      requests_.pop_front();
    }
    if (obs.has_mem_op && obs.mem_op.is_store) {
      if (stores_.empty()) {
        return fail("model retired a store but the RTL store log was empty");
      }
      const StoreEvent rtl_store = stores_.front();
      stores_.pop_front();
      if (rtl_store.addr != obs.mem_op.addr ||
          rtl_store.wdata != obs.mem_op.wdata ||
          rtl_store.wstrb != obs.mem_op.wstrb) {
        std::ostringstream reason;
        reason << "store mismatch: RTL addr=" << hex8(rtl_store.addr)
               << " wdata=" << hex8(rtl_store.wdata) << " wstrb=0x" << std::hex
               << static_cast<unsigned>(rtl_store.wstrb) << "; model addr="
               << hex8(obs.mem_op.addr) << " wdata=" << hex8(obs.mem_op.wdata)
               << " wstrb=0x" << obs.mem_op.wstrb;
        return fail(reason.str());
      }
      if (obs.mem_op.addr == kDoneAddr) {
        done_committed_ = true;
        if (!done_issued_ || !responder_.done_seen() ||
            !direct_mem_.sim_exit_requested()) {
          return fail("exit store retired before both memories received it");
        }
        if (direct_mem_.sim_exit_value() != done_value_) {
          return fail("done-store values differ between RTL and model");
        }
      }
    }
    return 0;
  }

  int fail(const std::string &reason) {
    divergence_dump(reason, rtl_history_, model_history_, stores_);
    return 1;
  }

  InterruptCheck interrupts_;
  bool saw_load_alone_ = false;
  unsigned levels_ = 0, mode_ = 0, pulse_ = 0;
  std::deque<std::pair<unsigned, unsigned>> requests_;
  Config config_;
  Vcore top_;
  ResponderMem responder_;
  mcore::DirectMem direct_mem_{nullptr, mcore::kMaxHarts};
  mcore::Hart hart_;
  std::mt19937 rng_;
  PortState imem_;
  PortState dmem_;
  std::deque<StoreEvent> stores_;
  std::deque<TraceRecord> rtl_history_;
  std::deque<TraceRecord> model_history_;
  uint64_t cycle_ = 0;
  InstructionCounts counts_;
  uint64_t commits_ = 0;
  uint64_t trap_steps_ = 0;
  CounterReads counters_;
  bool done_issued_ = false;
  bool done_committed_ = false;
  uint32_t done_value_ = 0;
  uint32_t inject_target_ = 0;
  uint32_t inject_data_ = 0;
  unsigned imem_backpressure_remaining_ = 0;
  unsigned dmem_backpressure_remaining_ = 0;
  bool imem_initial_window_started_ = false;
  bool dmem_initial_window_started_ = false;
  bool imem_offer_stalled_last_cycle_ = false;
  bool saw_multicycle_imem_backpressure_ = false;
  uint32_t stalled_imem_addr_ = 0;
};

}  // namespace

int main(int argc, char **argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  Config config;
  if (!parse_args(argc, argv, &config)) {
    std::cerr << "usage: " << argv[0]
              << " --bin FILE [--fixed-latency N | --random] [--seed N]"
                 " [--hart-id N] [--bad-mtvec] [--random-irqs]\n";
    return 2;
  }
  std::vector<uint8_t> image;
  std::string error;
  if (!load_binary(config.bin_path, &image, &error)) {
    std::cerr << "error: " << error << '\n';
    return 2;
  }
  std::cout << "LOCKSTEP seed=" << config.seed
            << " mode=" << (config.random_latency ? "random" : "fixed")
            << " latency=" << (config.random_latency ? 0 : config.fixed_latency)
            << " hart-id=" << config.hart_id
            << " image=" << config.bin_path << '\n';
  try {
    Simulation simulation(config, image);
    return simulation.run();
  } catch (const std::exception &exception) {
    std::cerr << "error: " << exception.what() << '\n';
    return 2;
  }
}
