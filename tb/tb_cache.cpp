// Drive the cache ports and compare responses, memory transfers and service events.
#include <verilated.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Vcache.h"

namespace {

constexpr uint8_t OP_READ = 0x00;
constexpr uint8_t OP_WRITE = 0x01;
constexpr uint8_t OP_LR = 0x02;
constexpr uint8_t OP_SC = 0x03;
constexpr uint8_t A_ADD = 0x20;
constexpr uint8_t A_SWAP = 0x21;
constexpr uint8_t A_XOR = 0x24;
constexpr uint8_t A_OR = 0x28;
constexpr uint8_t A_AND = 0x2c;
constexpr uint8_t A_MIN = 0x30;
constexpr uint8_t A_MAX = 0x34;
constexpr uint8_t A_MINU = 0x38;
constexpr uint8_t A_MAXU = 0x3c;

constexpr unsigned read_hit_latency() { return 2; }

const std::array<uint8_t, 9> kAmos = {
    A_SWAP, A_ADD, A_XOR, A_AND, A_OR, A_MIN, A_MAX, A_MINU, A_MAXU};

struct Geometry {
  std::string name = "default";
  unsigned capacity = 4096;
  unsigned assoc = 2;
  unsigned banks = 0;
  unsigned bank_id = 0;
  unsigned sets = 128;
  unsigned idx_lo = 4;
  unsigned idx_w = 7;

  uint32_t addr(unsigned tag, unsigned set, unsigned word = 0,
                unsigned low = 0) const {
    uint32_t a = (uint32_t(tag) << (idx_lo + idx_w)) |
                 ((set & (sets - 1)) << idx_lo) | ((word & 3) << 2) |
                 (low & 3);
    if (banks) a |= (bank_id & 3) << 4;
    return a;
  }
};

struct Req {
  uint8_t op = OP_READ;
  uint32_t addr = 0;
  uint32_t wdata = 0;
  uint8_t wstrb = 0xf;
  uint8_t hart = 0;
};

struct Event {
  uint64_t id = 0;
  uint8_t hart = 0;
  uint8_t op = 0;
  uint32_t addr = 0;
  uint32_t data = 0;
  bool sc_success = false;
};

struct Expected {
  uint64_t id = 0;
  Req req;
  uint32_t rdata = 0;
  bool check_rdata = true;
  bool sc_fail = false;
  Event event;
};

struct MemBeat {
  bool we = false;
  uint32_t line = 0;
  std::array<uint32_t, 4> words{};
};

struct Result {
  uint64_t id = 0;
  uint32_t rdata = 0;
  bool sc_fail = false;
  unsigned latency = 0;
  Event event;
  std::vector<MemBeat> mem;
};

std::string hex32(uint32_t x) {
  std::ostringstream os;
  os << "0x" << std::hex << std::setfill('0') << std::setw(8) << x;
  return os.str();
}

std::string op_name(uint8_t op) {
  switch (op) {
    case OP_READ: return "READ";
    case OP_WRITE: return "WRITE";
    case OP_LR: return "LR";
    case OP_SC: return "SC";
    case A_SWAP: return "AMOSWAP";
    case A_ADD: return "AMOADD";
    case A_XOR: return "AMOXOR";
    case A_AND: return "AMOAND";
    case A_OR: return "AMOOR";
    case A_MIN: return "AMOMIN";
    case A_MAX: return "AMOMAX";
    case A_MINU: return "AMOMINU";
    case A_MAXU: return "AMOMAXU";
    default: return "OP?";
  }
}

std::string event_string(const Event& e) {
  std::ostringstream os;
  os << "id=" << e.id << " h=" << unsigned(e.hart) << " " << op_name(e.op)
     << " a=" << hex32(e.addr) << " data=" << hex32(e.data)
     << " sc_success=" << e.sc_success;
  return os.str();
}

uint32_t amo_result(uint8_t op, uint32_t old, uint32_t rhs) {
  switch (op) {
    case A_SWAP: return rhs;
    case A_ADD: return old + rhs;
    case A_XOR: return old ^ rhs;
    case A_AND: return old & rhs;
    case A_OR: return old | rhs;
    case A_MIN:
      return int32_t(old) < int32_t(rhs) ? old : rhs;
    case A_MAX:
      return int32_t(old) < int32_t(rhs) ? rhs : old;
    case A_MINU: return old < rhs ? old : rhs;
    case A_MAXU: return old < rhs ? rhs : old;
    default: throw std::runtime_error("bad AMO op");
  }
}

uint32_t merge_word(uint32_t old, uint32_t data, uint8_t strobe) {
  uint32_t out = old;
  for (unsigned b = 0; b < 4; ++b) {
    if ((strobe >> b) & 1) {
      out = (out & ~(0xffu << (8 * b))) | (data & (0xffu << (8 * b)));
    }
  }
  return out;
}

class Reference {
 public:
  struct Reservation {
    bool valid = false;
    uint32_t line = 0;
  };

  void clear() {
    words_.clear();
    reservations_ = {};
  }

  static uint32_t initial(uint32_t addr) {
    uint32_t x = (addr & ~3u) ^ 0x9e3779b9u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
  }

  uint32_t word(uint32_t addr) const {
    const uint32_t a = addr & ~3u;
    const auto it = words_.find(a);
    return it == words_.end() ? initial(a) : it->second;
  }

  void set_word(uint32_t addr, uint32_t value) { words_[addr & ~3u] = value; }

  Expected accept(uint64_t id, const Req& req) {
    Expected x;
    x.id = id;
    x.req = req;
    x.event = Event{id, uint8_t(req.hart & 3), req.op, req.addr, 0, false};
    const uint32_t old = word(req.addr);
    const uint32_t line = req.addr >> 4;
    if (req.op == OP_READ) {
      x.rdata = old;
      x.event.data = old;
    } else if (req.op == OP_LR) {
      x.rdata = old;
      x.event.data = old;
      reservations_[req.hart & 3] = {true, line};
    } else if (req.op == OP_WRITE) {
      x.check_rdata = false;
      const uint32_t nw = merge_word(old, req.wdata, req.wstrb);
      set_word(req.addr, nw);
      x.event.data = nw;
      invalidate_others(req.hart, line);
    } else if (req.op == OP_SC) {
      Reservation& r = reservations_[req.hart & 3];
      const bool success = r.valid && r.line == line;
      r.valid = false;
      x.sc_fail = !success;
      x.rdata = success ? 0 : 1;
      x.event.sc_success = success;
      if (success) {
        set_word(req.addr, req.wdata);
        x.event.data = req.wdata;
        invalidate_others(req.hart, line);
      }
    } else if (req.op & 0x20) {
      const uint32_t nw = amo_result(req.op, old, req.wdata);
      x.rdata = old;
      set_word(req.addr, nw);
      x.event.data = nw;
      invalidate_others(req.hart, line);
    } else {
      throw std::runtime_error("reference received illegal op");
    }
    return x;
  }

 private:
  void invalidate_others(unsigned issuer, uint32_t line) {
    for (unsigned h = 0; h < 4; ++h) {
      if (h != (issuer & 3) && reservations_[h].valid &&
          reservations_[h].line == line) {
        reservations_[h].valid = false;
      }
    }
  }

  std::unordered_map<uint32_t, uint32_t> words_;
  std::array<Reservation, 4> reservations_{};
};

class Failure : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

class Sim {
 public:
  explicit Sim(Geometry geometry, uint32_t seed)
      : g(std::move(geometry)), seed_(seed), rng_(seed) {
    dut.clk = 0;
    dut.rst = 0;
    dut.req_val = 0;
    dut.resp_rdy = 0;
    dut.mem_req_rdy = 0;
    dut.mem_resp_val = 0;
    set_wide(dut.mem_resp_rline, poison_line(0));
    dut.eval();
  }

  Geometry g;
  Vcache dut;
  Reference ref;
  std::string case_name;
  bool max_delays = false;

  void reset() {
    dut.req_val = 0;
    dut.resp_rdy = 0;
    dut.mem_req_rdy = 0;
    dut.mem_resp_val = 0;
    pending_mem_ = false;
    mem_resp_delay_ = 0;
    mem_req_stall_ = 0;
    current_id_ = 0;
    expected_events_.clear();
    expected_responses_.clear();
    results_.clear();
    accept_cycle_.clear();
    event_seen_.clear();
    accepted_ = events_ = responses_ = 0;
    resp_seen_ = false;
    mem_req_held_ = false;
    mem_resp_held_ = false;
    expected_log_.clear();
    actual_log_.clear();
    mem_log_.clear();
    max_delays = false;
    ref.clear();
    backing_.clear();
    dut.rst = 1;
    for (unsigned i = 0; i < 3; ++i) raw_tick();
    dut.rst = 0;
    dut.eval();
  }

  void set_initial(uint32_t addr, uint32_t value) {
    ref.set_word(addr, value);
    backing_[addr & ~3u] = value;
  }

  uint32_t ref_word(uint32_t addr) const { return ref.word(addr); }

  Result issue(const Req& req, unsigned response_hold = std::numeric_limits<unsigned>::max()) {
    require(dut.req_rdy, "request issued while cache not idle");
    const uint64_t before = accepted_;
    drive_req(req);
    dut.req_val = 1;
    dut.resp_rdy = 0;
    step();
    require(accepted_ == before + 1, "request was not accepted from idle");
    const uint64_t id = next_id_ - 1;
    dut.req_val = 0;
    if (response_hold == std::numeric_limits<unsigned>::max()) {
      response_hold = rng_() % 5;
    }
    bool first = false;
    unsigned held = 0;
    for (unsigned watchdog = 0; watchdog < 10000; ++watchdog) {
      if (results_.count(id) && results_.at(id).latency != 0) first = true;
      dut.resp_rdy = first && held >= response_hold;
      if (first && !dut.resp_rdy) ++held;
      step();
      if (results_.count(id) && results_.at(id).latency != 0 &&
          expected_responses_.empty() && dut.req_rdy) {
        dut.resp_rdy = 0;
        return results_.at(id);
      }
    }
    fail("transaction watchdog expired");
  }

  std::vector<Result> stream(const std::vector<Req>& reqs) {
    require(dut.req_rdy, "stream did not begin idle");
    const uint64_t first_id = next_id_;
    const uint64_t completed_before = responses_;
    size_t presented = 0;
    drive_req(reqs[0]);
    dut.req_val = 1;
    dut.resp_rdy = 1;
    uint64_t old_accepted = accepted_;
    for (unsigned watchdog = 0; watchdog < 100000; ++watchdog) {
      step();
      if (accepted_ != old_accepted) {
        old_accepted = accepted_;
        ++presented;
        if (presented < reqs.size()) {
          drive_req(reqs[presented]);
          dut.req_val = 1;  // held while the preceding request is outstanding
        } else {
          dut.req_val = 0;
        }
      }
      if (responses_ - completed_before == reqs.size() && dut.req_rdy) break;
      if (watchdog == 99999) fail("back-to-back stream watchdog expired");
    }
    dut.req_val = 0;
    dut.resp_rdy = 0;
    std::vector<Result> out;
    for (size_t i = 0; i < reqs.size(); ++i) out.push_back(results_.at(first_id + i));
    return out;
  }

  void held_pair(const Req& first, const Req& next, unsigned hold, bool cancel = false) {
    const auto a = accepted_, e = events_, r = responses_;
    drive_req(first); dut.req_val = 1; dut.resp_rdy = 1; step();
    require(accepted_ == a+1, "cache missed the first request");
    drive_req(next); dut.req_val = 1;
    for (unsigned n=0; n<hold; ++n) {
      dut.resp_rdy = 0; step();
      require(accepted_ == a+1 && responses_ == r, "held offer accepted early");
      require(events_ == e+1, "held response must have exactly one first-cycle beat");
    }
    if (cancel) {
      require(hold > 0, "test must hold the response before reset");
      reset();
      dut.resp_rdy = 1;
      for (unsigned n=0; n<4; ++n) step();
      require(events_ == 0 && responses_ == 0 && accepted_ == 0,
              "reset leaked held transaction");
      dut.resp_rdy = 0;
      return;
    }
    dut.resp_rdy = 1; step();
    require(responses_ == r+1, "held response did not retire");
    require(accepted_ == a+2, "held next offer not accepted with previous response");
    dut.req_val = 0; step();
    require(responses_ == r+2 && events_ == e+2, "expected two service pulses and two replies");
    dut.resp_rdy = 0;
  }

  // A delayed response reaches state W. Hold a fast response for one edge to reach W too.
  std::vector<Result> w_pair(const Req& old, const Req& next, unsigned hold,
                             bool invalid_fields=false) {
    const auto a=accepted_, e=events_, r=responses_, id=next_id_;
    drive_req(old); dut.req_val=1; dut.resp_rdy=0; step();
    require(accepted_==a+1,"cache missed the first request");
    drive_req(next); dut.req_val=!invalid_fields;
    unsigned guard=0;
    while(!dut.resp_val) {
      step(); require(++guard<1000,"W pair response timeout");
      require(accepted_==a+1,"cache accepted another request before its first reply");
    }
    if(old.op==OP_READ && cycle_-accept_cycle_.at(id)==1) hold=std::max(hold,1u);
    for(unsigned n=0;n<hold;++n) {
      if(invalid_fields) drive_req(Req{uint8_t(n%4),g.addr(11+n,7+n),n*1234567u,uint8_t(n),uint8_t(n%4)});
      step();
      require(accepted_==a+1 && responses_==r,"request or reply transferred while the response was stalled");
      require(events_==e+1,"expected one service pulse while the reply was held");
    }
    drive_req(next); dut.req_val=1; dut.resp_rdy=1; dut.eval();
    require(dut.resp_val,"W release lost old response");
    step();
    require(accepted_ == a + 2 && responses_ == r + 1,
            "cache failed to take the next request when the reply was accepted");
    dut.req_val = 0;
    guard=0;
    while(responses_<r+2) { step(); require(++guard<1000,"W next response timeout"); }
    dut.req_val=0; dut.resp_rdy=0;
    require(events_==e+2 && accepted_==a+2,"expected two requests and two service pulses");
    return {results_.at(id),results_.at(id+1)};
  }

  void finish_case() {
    require(expected_events_.empty(), "missing service event at case end");
    require(expected_responses_.empty(), "missing response at case end");
    require(accepted_ == events_, "request/event count mismatch");
    require(accepted_ == responses_, "request/response count mismatch");
  }

  uint64_t cycle() const { return cycle_; }
  uint64_t accepted() const { return accepted_; }
  uint64_t events() const { return events_; }
  uint64_t responses() const { return responses_; }

  [[noreturn]] void fail(const std::string& message) const {
    std::ostringstream os;
    os << "case=" << case_name << " config=" << g.name << " seed=" << seed_
       << " cycle=" << cycle_ << "\n" << message << "\n"
       << "last expected service events:\n";
    dump_deque(os, expected_log_);
    os << "last actual service events:\n";
    dump_deque(os, actual_log_);
    os << "last memory handshakes:\n";
    dump_deque(os, mem_log_);
    throw Failure(os.str());
  }

  void require(bool condition, const std::string& message) const {
    if (!condition) fail(message);
  }

 private:
  template <typename Wide>
  static void set_wide(Wide& dst, const std::array<uint32_t, 4>& value) {
    for (unsigned i = 0; i < 4; ++i) dst[i] = value[i];
  }

  template <typename Wide>
  static std::array<uint32_t, 4> get_wide(const Wide& src) {
    return {src[0], src[1], src[2], src[3]};
  }

  static std::array<uint32_t, 4> poison_line(uint64_t cycle) {
    return {uint32_t(0xa5a50000u ^ cycle), uint32_t(0x5a5a0000u ^ (cycle * 3)),
            uint32_t(0xdead0000u ^ (cycle * 5)), uint32_t(0xbeef0000u ^ (cycle * 7))};
  }

  uint32_t backing_word(uint32_t addr) const {
    const uint32_t a = addr & ~3u;
    const auto it = backing_.find(a);
    return it == backing_.end() ? Reference::initial(a) : it->second;
  }

  std::array<uint32_t, 4> backing_line(uint32_t line) const {
    std::array<uint32_t, 4> out{};
    const uint32_t base = line << 4;
    for (unsigned i = 0; i < 4; ++i) out[i] = backing_word(base + 4 * i);
    return out;
  }

  void drive_req(const Req& r) {
    dut.req_op = r.op;
    dut.req_addr = r.addr;
    dut.req_wdata = r.wdata;
    dut.req_wstrb = r.wstrb;
    dut.req_hart = r.hart;
  }

  void raw_tick() {
    dut.clk = 1;
    dut.eval();
    dut.clk = 0;
    dut.eval();
    ++cycle_;
  }

  void prepare_inputs() {
    if (dut.mem_req_val) {
      dut.mem_req_rdy = (mem_req_stall_ == 0);
    } else {
      dut.mem_req_rdy = 0;
    }
    if (pending_mem_ && mem_resp_delay_ == 0) {
      dut.mem_resp_val = 1;
      set_wide(dut.mem_resp_rline, pending_line_);
    } else {
      dut.mem_resp_val = 0;
      // Change invalid data every cycle to catch a cache that uses it.
      set_wide(dut.mem_resp_rline, poison_line(cycle_));
    }
  }

  void step() {
    prepare_inputs();
    dut.eval();
    observe();
    const bool req_hs = dut.req_val && dut.req_rdy;
    const bool response_hs = dut.resp_val && dut.resp_rdy;
    const bool mem_req_hs = dut.mem_req_val && dut.mem_req_rdy;
    const bool mem_resp_hs = dut.mem_resp_val && dut.mem_resp_rdy;
    Req accepted_req;
    if (req_hs) {
      accepted_req = Req{uint8_t(dut.req_op), uint32_t(dut.req_addr),
                         uint32_t(dut.req_wdata), uint8_t(dut.req_wstrb),
                         uint8_t(dut.req_hart)};
    }
    MemBeat beat;
    if (mem_req_hs) {
      beat.we = dut.mem_req_we;
      beat.line = dut.mem_req_addr;
      beat.words = get_wide(dut.mem_req_wline);
    }
    dut.clk = 1;
    dut.eval();
    if (mem_req_hs) accept_memory(beat);
    if (mem_resp_hs) {
      pending_mem_ = false;
      dut.mem_resp_val = 0;
      mem_resp_held_ = false;
    }
    if (response_hs) {
      require(!expected_responses_.empty(), "response handshake without expectation");
      expected_responses_.pop_front();
      ++responses_;
      current_id_ = 0;
      resp_seen_ = false;
    }
    // Finish the old request before accepting the next one on the same edge.
    if (req_hs) accept_core(accepted_req);
    if (!mem_req_hs && dut.mem_req_val && !dut.mem_req_rdy && mem_req_stall_ > 0) {
      --mem_req_stall_;
    }
    if (!mem_req_hs && pending_mem_ && !dut.mem_resp_val && mem_resp_delay_ > 0) {
      --mem_resp_delay_;
    }
    dut.clk = 0;
    dut.eval();
    ++cycle_;
  }

  void accept_core(const Req& req) {
    require(current_id_ == 0, "second core request before old response");
    const uint64_t id = next_id_++;
    Expected x = ref.accept(id, req);
    expected_events_.push_back(x.event);
    expected_responses_.push_back(x);
    Result result;
    result.id = id;
    result.event = x.event;
    results_[id] = result;
    accept_cycle_[id] = cycle_;
    current_id_ = id;
    ++accepted_;
    push32(expected_log_, event_string(x.event));
  }

  void accept_memory(const MemBeat& beat) {
    require(current_id_ != 0, "memory request without active core request");
    require(!pending_mem_, "second memory request while response pending");
    if (g.banks) {
      require((beat.line & 3) == g.bank_id,
              "memory-side line lost bank bits: line=" + hex32(beat.line));
    }
    results_.at(current_id_).mem.push_back(beat);
    std::ostringstream ml;
    ml << "id=" << current_id_ << " " << (beat.we ? "WB" : "REFILL")
       << " line=" << hex32(beat.line) << " words=";
    for (uint32_t w : beat.words) ml << hex32(w) << " ";
    push32(mem_log_, ml.str());
    if (beat.we) {
      const uint32_t base = beat.line << 4;
      std::array<uint32_t, 4> expected{};
      for (unsigned i = 0; i < 4; ++i) expected[i] = ref.word(base + 4 * i);
      if (beat.words != expected) {
        std::ostringstream os;
        os << "writeback line mismatch line=" << hex32(beat.line) << " got=";
        for (uint32_t w : beat.words) os << hex32(w) << " ";
        os << "expected=";
        for (uint32_t w : expected) os << hex32(w) << " ";
        fail(os.str());
      }
      for (unsigned i = 0; i < 4; ++i) backing_[base + 4 * i] = beat.words[i];
      pending_line_ = poison_line(cycle_ ^ 0x55aa);
    } else {
      pending_line_ = backing_line(beat.line);
    }
    pending_mem_ = true;
    const unsigned latency = max_delays ? 16 : 1 + (rng_() % 16);
    mem_resp_delay_ = latency - 1;
    mem_req_stall_ = max_delays ? 8 : rng_() % 9;
  }

  void observe() {
    if (dut.mem_req_val && !dut.mem_req_rdy) {
      const MemBeat now{bool(dut.mem_req_we), uint32_t(dut.mem_req_addr),
                        get_wide(dut.mem_req_wline)};
      if (mem_req_held_) {
        require(now.we == held_mem_req_.we && now.line == held_mem_req_.line &&
                    now.words == held_mem_req_.words,
                "memory request changed while stalled");
      }
      held_mem_req_ = now;
      mem_req_held_ = true;
    } else {
      mem_req_held_ = false;
    }

    if (dut.mem_resp_val && !dut.mem_resp_rdy) {
      const auto now = get_wide(dut.mem_resp_rline);
      if (mem_resp_held_) require(now == held_mem_resp_, "memory response changed while stalled");
      held_mem_resp_ = now;
      mem_resp_held_ = true;
    } else if (!dut.mem_resp_val || dut.mem_resp_rdy) {
      mem_resp_held_ = false;
    }

    if(dut.resp_val) require(!expected_responses_.empty(), "response for never-accepted request");
    if (dut.svc_val)
      require(dut.resp_val && !resp_seen_, "service beat outside first resp_val cycle");
    if (dut.svc_val) {
      require(!expected_events_.empty(), "unexpected/duplicate service event");
      const Event got{expected_events_.front().id, uint8_t(dut.svc_hart),
                      uint8_t(dut.svc_op), uint32_t(dut.svc_addr),
                      uint32_t(dut.svc_data), bool(dut.svc_sc_success)};
      const Event exp = expected_events_.front();
      push32(actual_log_, event_string(got));
      if (got.hart != exp.hart || got.op != exp.op || got.addr != exp.addr ||
          got.data != exp.data || got.sc_success != exp.sc_success) {
        fail("event mismatch\n  got: " + event_string(got) +
             "\n  exp: " + event_string(exp));
      }
      event_seen_.insert(exp.id);  // Service must precede first resp_val.
      expected_events_.pop_front();
      ++events_;
    }

    if (dut.resp_val) {
      require(!expected_responses_.empty(), "unexpected response");
      const Expected& exp = expected_responses_.front();
      if (!resp_seen_) {
        require(event_seen_.count(exp.id) != 0,
                "event did not fire by first resp_val cycle");
        if (exp.check_rdata && uint32_t(dut.resp_rdata) != exp.rdata) {
          fail("response rdata mismatch for id=" + std::to_string(exp.id) +
               " got=" + hex32(dut.resp_rdata) + " expected=" + hex32(exp.rdata));
        }
        require(bool(dut.resp_sc_fail) == exp.sc_fail,
                "response sc_fail mismatch for id=" + std::to_string(exp.id));
        Result& r = results_.at(exp.id);
        r.rdata = dut.resp_rdata;
        r.sc_fail = dut.resp_sc_fail;
        r.latency = unsigned(cycle_ - accept_cycle_.at(exp.id) + 1);
        resp_hold_data_ = dut.resp_rdata;
        resp_hold_sc_ = dut.resp_sc_fail;
        resp_seen_ = true;
      } else {
        require(uint32_t(dut.resp_rdata) == resp_hold_data_ &&
                    bool(dut.resp_sc_fail) == resp_hold_sc_,
                "response payload changed under backpressure");
      }
    }
  }

  static void push32(std::deque<std::string>& q, std::string value) {
    q.push_back(std::move(value));
    if (q.size() > 32) q.pop_front();
  }

  static void dump_deque(std::ostringstream& os, const std::deque<std::string>& q) {
    if (q.empty()) os << "  <none>\n";
    for (const auto& s : q) os << "  " << s << "\n";
  }

  uint32_t seed_;
  std::mt19937 rng_;
  uint64_t cycle_ = 0;
  uint64_t next_id_ = 1;
  uint64_t current_id_ = 0;
  uint64_t accepted_ = 0;
  uint64_t events_ = 0;
  uint64_t responses_ = 0;
  std::deque<Event> expected_events_;
  std::deque<Expected> expected_responses_;
  std::unordered_map<uint64_t, Result> results_;
  std::unordered_map<uint64_t, uint64_t> accept_cycle_;
  std::unordered_set<uint64_t> event_seen_;
  std::unordered_map<uint32_t, uint32_t> backing_;
  bool pending_mem_ = false;
  unsigned mem_resp_delay_ = 0;
  unsigned mem_req_stall_ = 0;
  std::array<uint32_t, 4> pending_line_{};
  bool mem_req_held_ = false;
  MemBeat held_mem_req_;
  bool mem_resp_held_ = false;
  std::array<uint32_t, 4> held_mem_resp_{};
  bool resp_seen_ = false;
  uint32_t resp_hold_data_ = 0;
  bool resp_hold_sc_ = false;
  std::deque<std::string> expected_log_;
  std::deque<std::string> actual_log_;
  std::deque<std::string> mem_log_;
};

Req rd(uint32_t a, unsigned h = 0) { return {OP_READ, a, 0, 0, uint8_t(h)}; }
Req wr(uint32_t a, uint32_t d, uint8_t s = 0xf, unsigned h = 0) {
  return {OP_WRITE, a, d, s, uint8_t(h)};
}
Req lr(uint32_t a, unsigned h = 0) { return {OP_LR, a, 0, 0xf, uint8_t(h)}; }
Req sc(uint32_t a, uint32_t d, unsigned h = 0) {
  return {OP_SC, a, d, 0xf, uint8_t(h)};
}
Req amo(uint8_t op, uint32_t a, uint32_t d, unsigned h = 0) {
  return {op, a, d, 0xf, uint8_t(h)};
}

void expect_mem(const Sim& sim, const Result& r, std::initializer_list<bool> wes,
                const std::string& label) {
  sim.require(r.mem.size() == wes.size(), label + " memory beat count got=" +
                  std::to_string(r.mem.size()) + " expected=" + std::to_string(wes.size()));
  size_t i = 0;
  for (bool we : wes) {
    sim.require(r.mem[i].we == we, label + " memory beat order/type mismatch");
    ++i;
  }
}

class Runner {
 public:
  explicit Runner(Sim& sim) : sim_(sim) {}

  void run(const std::string& name, const std::function<void()>& test) {
    sim_.case_name = name;
    sim_.reset();
    test();
    sim_.finish_case();
  }

 private:
  Sim& sim_;
};

void dirty_victim_setup(Sim& s, uint32_t a, uint32_t b) {
  s.issue(rd(a));
  if (s.g.assoc == 2) s.issue(rd(b));
  s.issue(wr(a, 0x11223344));
  if (s.g.assoc == 2) s.issue(rd(b));  // make dirty A the LRU victim
}

void check_fills(Sim& s, Runner& r) {
  const uint32_t a = s.g.addr(1, 3, 0);
  const uint32_t b = s.g.addr(2, 3, 0);
  const uint32_t c = s.g.addr(3, 3, 0);

  r.run("read-hit", [&] {
    s.issue(rd(a));
    const Result x = s.issue(rd(a));
    expect_mem(s, x, {}, "read hit");
    s.require(x.latency == read_hit_latency(), "read-hit latency got=" + std::to_string(x.latency));
  });
  r.run("write-hit", [&] {
    s.issue(rd(a));
    Result x = s.issue(wr(a, 0xa1b2c3d4));
    expect_mem(s, x, {}, "write hit");
    s.require(x.latency == 4, "write-hit latency got=" + std::to_string(x.latency));
    s.require(s.issue(rd(a)).rdata == 0xa1b2c3d4, "write hit did not merge/store");
  });
  r.run("read-refill", [&] {
    Result x = s.issue(rd(a));
    expect_mem(s, x, {false}, "clean read miss");
    s.require(x.mem[0].line == (a >> 4), "refill line address mismatch");
  });
  r.run("write-allocate", [&] {
    Result x = s.issue(wr(a, 0x76543210));
    expect_mem(s, x, {false}, "clean write miss");
    s.require(s.issue(rd(a)).rdata == 0x76543210, "write-allocate value mismatch");
  });
  r.run("dirty-read-miss", [&] {
    dirty_victim_setup(s, a, b);
    Result x = s.issue(rd(c));
    expect_mem(s, x, {true, false}, "dirty-victim read miss");
    s.require(x.mem[0].line == (a >> 4) && x.mem[1].line == (c >> 4),
              "writeback/refill addresses or ordering wrong");
  });
  r.run("dirty-write-miss", [&] {
    dirty_victim_setup(s, a, b);
    Result x = s.issue(wr(c, 0xc001d00d));
    expect_mem(s, x, {true, false}, "dirty-victim write miss");
    s.require(s.issue(rd(c)).rdata == 0xc001d00d, "dirty miss write value mismatch");
  });
  r.run("refill-byte-write", [&] {
    const uint32_t a2 = a + 8;
    s.issue(rd(a));
    Result hit = s.issue(rd(a2));
    expect_mem(s, hit, {}, "different word after refill");
    const uint32_t old = s.ref_word(a2);
    s.issue(wr(a2, 0x00aa0000, 0x4));
    if (s.g.assoc == 2) {
      s.issue(rd(b));
      s.issue(rd(b));
    }
    Result ev = s.issue(rd(c));
    expect_mem(s, ev, {true, false}, "refill/store eviction");
    s.require(s.issue(rd(a2)).rdata == merge_word(old, 0x00aa0000, 0x4),
              "refilled word lost a byte write");
  });
  if (s.g.assoc == 2) {
    r.run("empty-ways", [&] {
      expect_mem(s, s.issue(rd(a)), {false}, "first invalid way fill");
      expect_mem(s, s.issue(rd(b)), {false}, "second invalid way fill");
      expect_mem(s, s.issue(rd(a)), {}, "first line after second fill");
      expect_mem(s, s.issue(rd(b)), {}, "second line after second fill");
    });
    r.run("least-recent-way", [&] {
      s.issue(rd(a)); s.issue(rd(b)); s.issue(rd(a));
      s.issue(rd(c));
      expect_mem(s, s.issue(rd(a)), {}, "MRU A after C fill");
      expect_mem(s, s.issue(rd(b)), {false}, "LRU B must have been evicted");
    });
    r.run("update-recency", [&] {
      const std::array<Req, 4> touches = {rd(a), wr(a, 0x12345678), lr(a),
                                         amo(A_XOR, a, 0x55aa55aa)};
      for (const Req& touch : touches) {
        s.reset();
        s.issue(rd(a));
        s.issue(rd(b)); s.issue(touch); s.issue(rd(c));
        expect_mem(s, s.issue(rd(a)), {}, "LRU completed-access promotion");
      }
      s.reset();
      s.issue(rd(a)); s.issue(rd(b));
      Result bad = s.issue(sc(a, 0xfacefeed));
      s.require(bad.sc_fail, "SC succeeded without a reservation");
      s.issue(rd(c));
      expect_mem(s, s.issue(rd(a)), {false}, "failed SC must not update LRU");
    });
  }
  r.run("delayed-writeback", [&] {
    s.max_delays = true;
    dirty_victim_setup(s, a, b);
    Result x = s.issue(rd(c), 4);
    s.max_delays = false;
    expect_mem(s, x, {true, false}, "max-delay dirty miss");
  });
  r.run("adjacent-requests", [&] {
    const auto out = s.stream({rd(a), wr(a, 0x11112222), rd(b), rd(a), rd(c),
                               wr(c + 4, 0xaabbccdd, 0x5), rd(c + 4)});
    s.require(out.size() == 7, "back-to-back stream response count wrong");
    s.require(out.back().rdata == s.ref_word(c + 4), "back-to-back final read mismatch");
  });
  r.run("tag-conflicts", [&] {
    std::vector<uint32_t> addrs;
    for (unsigned tag = 1; tag <= s.g.assoc + 4; ++tag) {
      const uint32_t x = s.g.addr(tag, 5, tag & 3);
      addrs.push_back(x);
      s.issue(wr(x, 0x60000000u + tag));
    }
    for (size_t i = 0; i < addrs.size(); ++i) {
      s.require(s.issue(rd(addrs[i])).rdata == 0x60000001u + i,
                "conflict alias returned wrong data");
    }
  });
}

void check_byte_writes(Sim& s, Runner& r) {
  r.run("byte-lanes", [&] {
    for (unsigned word = 0; word < 4; ++word) {
      for (unsigned byte = 0; byte < 4; ++byte) {
        s.reset();
        const uint32_t a = s.g.addr(1, word + 1, word);
        s.issue(rd(a));
        const uint32_t old = s.ref_word(a);
        const uint32_t data = 0x10203040u ^ (word * 0x11111111u);
        Result w = s.issue(wr(a, data, 1u << byte));
        s.require(w.event.data == merge_word(old, data, 1u << byte), "svc_data mismatch");
        s.require(s.issue(rd(a)).rdata == merge_word(old, data, 1u << byte),
                  "byte merge mismatch");
      }
    }
  });
  r.run("halfwords", [&] {
    const uint32_t a = s.g.addr(1, 7, 1);
    s.issue(rd(a));
    for (uint8_t strobe : {uint8_t(0x3), uint8_t(0xc)}) {
      const uint32_t old = s.ref_word(a);
      s.issue(wr(a, 0xa55ac33c, strobe));
      s.require(s.issue(rd(a)).rdata == merge_word(old, 0xa55ac33c, strobe),
                "halfword merge mismatch");
    }
  });
  r.run("words", [&] {
    const uint32_t a = s.g.addr(1, 8, 2);
    s.issue(rd(a)); s.issue(wr(a, 0x89abcdef, 0xf));
    s.require(s.issue(rd(a)).rdata == 0x89abcdef, "full store mismatch");
  });
  r.run("refill-merge", [&] {
    for (uint8_t strobe : {uint8_t(1), uint8_t(2), uint8_t(4), uint8_t(8),
                           uint8_t(3), uint8_t(12)}) {
      s.reset();
      const uint32_t a = s.g.addr(1, 9, 3);
      const uint32_t old = s.ref_word(a);
      Result w = s.issue(wr(a, 0x55aa33cc, strobe));
      expect_mem(s, w, {false}, "write-allocate");
      s.require(s.issue(rd(a)).rdata == merge_word(old, 0x55aa33cc, strobe),
                "refill merge mismatch");
    }
  });
  r.run("cumulative-writes", [&] {
    const uint32_t a = s.g.addr(1, 10, 2);
    const uint32_t b = s.g.addr(2, 10, 0);
    const uint32_t c = s.g.addr(3, 10, 0);
    s.issue(rd(a));
    s.issue(wr(a, 0x00000011, 0x1));
    s.issue(wr(a, 0x00002200, 0x2));
    s.issue(wr(a, 0x00330000, 0x4));
    s.issue(wr(a, 0x44000000, 0x8));
    s.require(s.issue(rd(a)).rdata == 0x44332211, "accumulated word mismatch");
    if (s.g.assoc == 2) { s.issue(rd(b)); s.issue(rd(b)); }
    expect_mem(s, s.issue(rd(c)), {true, false}, "final dirty eviction");
  });
  r.run("service-byte-mask", [&] {
    const uint32_t a = s.g.addr(1, 11, 1);
    s.issue(rd(a));
    const uint32_t old = s.ref_word(a);
    Result w = s.issue(wr(a, 0xbeefcafe, 0xa));
    s.require(w.event.data == merge_word(old, 0xbeefcafe, 0xa),
              "post-merge service data mismatch");
  });
}

void check_atomics(Sim& s, Runner& r) {
  const std::array<std::string, 9> nums = {"swap", "add", "xor", "and", "or",
                                           "min", "max", "minu", "maxu"};
  const std::array<std::pair<uint32_t, uint32_t>, 6> vectors = {{
      {0x7fffffffu, 1}, {0x80000000u, 1}, {0xffffffffu, 0},
      {0u, 0xffffffffu}, {0x80000000u, 0x80000000u}, {0xffffffffu, 1}}};
  for (size_t oi = 0; oi < kAmos.size(); ++oi) {
    r.run(nums[oi], [&, oi] {
      const uint8_t op = kAmos[oi];
      for (size_t vi = 0; vi < vectors.size(); ++vi) {
        s.reset();
        const uint32_t a = s.g.addr(1, 20 + vi, vi & 3);
        const auto [old, rhs] = vectors[vi];
        s.set_initial(a, old);
        s.issue(rd(a));
        Result x = s.issue(amo(op, a, rhs, vi & 3));
        const uint32_t nw = amo_result(op, old, rhs);
        s.require(x.rdata == old, "AMO response was not old word");
        s.require(x.event.data == nw, "AMO service data was not new word");
        s.require(s.issue(rd(a)).rdata == nw, "AMO result not stored");
      }
      if (op == A_ADD || op == A_MAXU) {
        s.reset();
        uint32_t a = s.g.addr(1, 30, 0);
        s.set_initial(a, 0x80000000u);
        expect_mem(s, s.issue(amo(op, a, 3)), {false}, "AMO clean miss");
        s.reset();
        const uint32_t va = s.g.addr(1, 31, 0);
        const uint32_t vb = s.g.addr(2, 31, 0);
        const uint32_t target = s.g.addr(3, 31, 0);
        dirty_victim_setup(s, va, vb);
        Result miss = s.issue(amo(op, target, 7));
        expect_mem(s, miss, {true, false}, "AMO dirty-evict miss");
        s.require(s.issue(rd(target)).rdata == s.ref_word(target), "AMO miss did not store");
      }
    });
  }
}

void check_reservations(Sim& s, Runner& r) {
  const uint32_t x = s.g.addr(1, 40, 0);
  const uint32_t y = s.g.addr(1, 41, 0);
  const uint32_t z = s.g.addr(1, 42, 0);
  r.run("successful-sc", [&] {
    s.issue(lr(x, 0)); Result q = s.issue(sc(x, 0x11111111, 0));
    s.require(!q.sc_fail && q.event.sc_success, "SC failed");
    s.require(s.issue(rd(x)).rdata == 0x11111111, "SC did not store");
  });
  r.run("remote-store", [&] {
    s.issue(lr(x, 0)); s.issue(wr(x, 0x22222222, 0xf, 1));
    s.require(s.issue(sc(x, 0x33333333, 0)).sc_fail, "store did not clear h0");
  });
  r.run("remote-amo", [&] {
    s.issue(lr(x, 0)); s.issue(amo(A_ADD, x, 1, 1));
    s.require(s.issue(sc(x, 3, 0)).sc_fail, "AMO did not clear h0");
  });
  r.run("competing-reservations", [&] {
    for (unsigned lr_order = 0; lr_order < 2; ++lr_order) {
      for (unsigned winner = 0; winner < 2; ++winner) {
        s.reset();
        s.issue(lr(x, lr_order)); s.issue(lr(x, 1 - lr_order));
        s.require(!s.issue(sc(x, 0x100 + winner, winner)).sc_fail,
                  "first SC failed");
        s.require(s.issue(sc(x, 0x200 + winner, 1 - winner)).sc_fail,
                  "second SC succeeded");
      }
    }
  });
  r.run("consume-reservation", [&] {
    s.issue(lr(x, 0)); s.require(!s.issue(sc(x, 1, 0)).sc_fail, "first failed");
    s.require(s.issue(sc(x, 2, 0)).sc_fail, "second succeeded");
    s.issue(lr(x, 0)); s.issue(lr(y, 0));
    s.require(s.issue(sc(x, 3, 0)).sc_fail, "mismatch succeeded");
    s.require(s.issue(sc(y, 4, 0)).sc_fail, "failed SC did not consume entry");
  });
  r.run("failed-sc-data", [&] {
    s.issue(rd(x)); const uint32_t old = s.ref_word(x);
    Result fail_cached = s.issue(sc(x, 0xabcdef01, 2));
    expect_mem(s, fail_cached, {}, "cached failed SC");
    s.require(s.issue(rd(x)).rdata == old, "failed SC changed cached word");
    const uint32_t uncached = s.g.addr(7, 55, 0);
    Result fail_uncached = s.issue(sc(uncached, 0x13579bdf, 3));
    expect_mem(s, fail_uncached, {}, "uncached failed SC");
    s.require(fail_uncached.latency == 3, "failed-SC latency got=" +
                                             std::to_string(fail_uncached.latency));
  });
  r.run("line-mismatch", [&] {
    s.issue(lr(x, 0)); s.require(s.issue(sc(y, 1, 0)).sc_fail, "line mismatch succeeded");
  });
  r.run("unrelated-traffic", [&] {
    s.issue(lr(x, 0)); s.issue(wr(y, 1, 0xf, 1)); s.issue(amo(A_SWAP, z, 2, 1));
    s.require(!s.issue(sc(x, 3, 0)).sc_fail, "unrelated lines cleared reservation");
  });
  r.run("own-bank-write", [&] {
    s.issue(lr(x, 0)); s.issue(wr(x, 0x44, 0xf, 0));
    s.require(!s.issue(sc(x, 0x55, 0)).sc_fail, "own store cleared bank entry");
    s.reset(); s.issue(lr(x, 0)); s.issue(amo(A_ADD, x, 1, 0));
    s.require(!s.issue(sc(x, 0x66, 0)).sc_fail, "own AMO cleared bank entry");
  });
  r.run("sc-after-eviction", [&] {
    s.issue(lr(x, 0));
    for (unsigned tag = 2; tag <= s.g.assoc + 2; ++tag) s.issue(rd(s.g.addr(tag, 40, 0)));
    Result q = s.issue(sc(x, 0x77778888, 0));
    s.require(!q.sc_fail, "reservation did not survive eviction");
    s.require(std::any_of(q.mem.begin(), q.mem.end(), [](const MemBeat& m) { return !m.we; }),
              "successful SC did not refill evicted line");
    s.require(s.issue(rd(x)).rdata == 0x77778888, "SC data missing");
  });
  r.run("independent-harts", [&] {
    std::array<uint32_t, 4> lines{};
    for (unsigned h = 0; h < 4; ++h) {
      lines[h] = s.g.addr(1, 60 + h, h);
      s.issue(lr(lines[h], h));
    }
    for (unsigned h = 0; h < 4; ++h) {
      s.issue(rd(lines[(h + 1) & 3], (h + 2) & 3));
      s.require(!s.issue(sc(lines[h], 0x9000 + h, h)).sc_fail,
                "independent reservation failed hart=" + std::to_string(h));
    }
  });
  r.run("replace-reservation", [&] {
    s.issue(lr(x, 0)); s.issue(lr(y, 0));
    s.require(!s.issue(sc(y, 1, 0)).sc_fail, "latest LR did not succeed");
    s.reset(); s.issue(lr(x, 0)); s.issue(lr(y, 0));
    s.require(s.issue(sc(x, 1, 0)).sc_fail, "superseded LR succeeded");
  });
  r.run("failed-peer-sc", [&] {
    s.issue(lr(x, 0));
    Result bad = s.issue(sc(x, 1, 1));
    s.require(bad.sc_fail && !bad.event.sc_success && bad.event.data == 0,
              "h1 failed-SC event wrong");
    s.require(!s.issue(sc(x, 2, 0)).sc_fail, "failed SC cleared other hart");
  });
}

void check_services(Sim& s, Runner& r) {
  const uint32_t x = s.g.addr(1, 70, 1, 3);
  r.run("service-count", [&] {
    s.stream({rd(x, 0), wr(x, 0xaabbccdd, 0x5, 1), lr(x, 2),
              sc(x, 0x12345678, 3), amo(A_XOR, x, 0xffffffff, 0)});
    s.require(s.accepted() == 5 && s.events() == 5, "exact event count failed");
  });
  r.run("service-order", [&] {
    for (unsigned i = 0; i < 12; ++i) {
      const uint32_t a = s.g.addr(1 + (i % 3), 71 + (i % 2), i & 3, i & 3);
      s.issue((i & 1) ? wr(a, 0x1000 + i, 0xf, i & 3) : rd(a, i & 3), i % 5);
    }
  });
  r.run("service-data", [&] {
    s.set_initial(x, 0x11223344);
    s.require(s.issue(rd(x, 0)).event.data == 0x11223344, "READ data");
    Result w = s.issue(wr(x, 0xaabbccdd, 0x5, 1));
    s.require(w.event.data == s.ref_word(x), "WRITE post-merge data");
    s.require(s.issue(lr(x, 2)).event.data == s.ref_word(x), "LR data");
    Result a = s.issue(amo(A_ADD, x, 7, 3));
    s.require(a.event.data == s.ref_word(x), "AMO new data");
    s.issue(lr(x, 2)); Result q = s.issue(sc(x, 0xcafef00d, 2));
    s.require(q.event.data == 0xcafef00d && q.event.sc_success, "SC data/success");
  });
  r.run("failed-sc-service", [&] {
    Result q = s.issue(sc(x, 0xdeadbeef, 0));
    s.require(q.sc_fail && q.event.data == 0 && !q.event.sc_success,
              "service pulse for the failed SC has the wrong result");
  });

}

Req random_req(std::mt19937& rng, const Geometry& g,
               const std::vector<uint32_t>& pool) {
  const unsigned pick = rng() % 100;
  uint8_t op;
  if (pick < 38) op = OP_READ;
  else if (pick < 68) op = OP_WRITE;
  else if (pick < 75) op = OP_LR;
  else if (pick < 82) op = OP_SC;
  else op = kAmos[rng() % kAmos.size()];
  uint32_t addr = pool[rng() % pool.size()];
  addr = (addr & ~0xfu) | ((rng() & 3) << 2) | (rng() & 3);
  if (g.banks) addr = (addr & ~0x30u) | (g.bank_id << 4);
  return {op, addr, uint32_t(rng()), uint8_t(rng() & 0xf), uint8_t(rng() & 3)};
}

void soak(Sim& s, unsigned count, uint32_t seed) {
  std::mt19937 rng(seed ^ 0x736f616bu);
  std::vector<uint32_t> pool;
  // Most addresses compete for one set. A few use other sets.
  for (unsigned set = 0; set < std::min(16u, s.g.sets); ++set) {
    for (unsigned tag = 1; tag <= 8; ++tag) pool.push_back(s.g.addr(tag, set));
  }
  for (unsigned i = 0; i < 64; ++i) pool.push_back(s.g.addr(0x40 + i, i % s.g.sets));
  std::unordered_set<uint32_t> touched;
  std::array<uint64_t, 13> op_counts{};
  for (unsigned i = 0; i < count; ++i) {
    Req q = random_req(rng, s.g, pool);
    size_t op_index = 0;
    if (q.op == OP_READ) op_index = 0;
    else if (q.op == OP_WRITE) op_index = 1;
    else if (q.op == OP_LR) op_index = 2;
    else if (q.op == OP_SC) op_index = 3;
    else {
      const auto it = std::find(kAmos.begin(), kAmos.end(), q.op);
      s.require(it != kAmos.end(), "generator emitted an illegal AMO");
      op_index = 4 + size_t(it - kAmos.begin());
    }
    ++op_counts[op_index];
    touched.insert(q.addr & ~3u);
    s.issue(q);
  }
  for (size_t i = 0; i < op_counts.size(); ++i) {
    s.require(op_counts[i] != 0, "random soak omitted operation class index=" +
                                      std::to_string(i));
  }
  for (uint32_t a : touched) {
    const uint32_t expected = s.ref_word(a);
    s.require(s.issue(rd(a, rng() & 3)).rdata == expected,
              "final readback mismatch at " + hex32(a));
  }
  std::cout << "random accesses, case=" << s.case_name << " ops=" << count
            << " drain_words=" << touched.size() << " seed=" << seed << "\n";
}

void check_banked_addresses(Sim& s, Runner& r, unsigned soak_ops, uint32_t seed) {
  r.run("route-bits", [&] {
    for (unsigned i = 0; i < 32; ++i) {
      uint32_t a = s.g.addr(1 + (i & 3), i % s.g.sets, i & 3);
      s.require(((a >> 4) & 3) == s.g.bank_id, "test generated an address for the wrong bank");
      s.issue(rd(a));
    }
  });
  r.run("bank-tag-conflict", [&] {
    const uint32_t a = s.g.addr(1, 5);
    const uint32_t b = s.g.addr(2, 5);
    const uint32_t c = s.g.addr(3, 5);
    s.issue(rd(a)); s.issue(rd(b)); s.issue(rd(a)); s.issue(rd(c));
    expect_mem(s, s.issue(rd(b)), {false}, "same-index tag conflict");
  });
  r.run("bank-writeback", [&] {
    const uint32_t a = s.g.addr(1, 6);
    const uint32_t b = s.g.addr(2, 6);
    const uint32_t c = s.g.addr(3, 6);
    dirty_victim_setup(s, a, b);
    Result q = s.issue(rd(c));
    expect_mem(s, q, {true, false}, "writeback/refill");
    for (const auto& m : q.mem)
      s.require((m.line & 3) == s.g.bank_id, "bank bits absent on memory request");
  });
  r.run("bank-aliases", [&] {
    const uint32_t a = s.g.addr(1, 7);
    const uint32_t tag_alias = s.g.addr(2, 7);
    const uint32_t other_set = s.g.addr(1, 8);
    s.set_initial(a, 0x11111111); s.set_initial(tag_alias, 0x22222222);
    s.set_initial(other_set, 0x33333333);
    s.require(s.issue(rd(a)).rdata == 0x11111111, "first tag data");
    s.require(s.issue(rd(tag_alias)).rdata == 0x22222222, "high tag aliased");
    s.require(s.issue(rd(other_set)).rdata == 0x33333333, "set index aliased");
    expect_mem(s, s.issue(rd(a)), {}, "distinct-set preservation");
  });
  r.run("random-bank-accesses", [&] { soak(s, soak_ops, seed); });
}

void check_latencies(Sim& s, Runner& r) {
  const uint32_t a = s.g.addr(1, 80, 0);
  r.run("read-latency", [&] { s.issue(rd(a)); s.require(s.issue(rd(a)).latency == read_hit_latency(),
      "read hit latency"); });
  r.run("write-latency", [&] {
    s.issue(rd(a));
    s.require(s.issue(wr(a, 1)).latency == 4, "expected a four-cycle write hit");
  });
  r.run("atomic-latency", [&] {
    s.require(s.issue(sc(a, 1, 3)).latency == 3, "expected a three-cycle failed SC");
    s.issue(rd(a));
    s.require(s.issue(amo(A_ADD, a, 1)).latency == 5, "expected a five-cycle AMO hit");
    s.require(s.issue(lr(a)).latency == 4, "expected a four-cycle LR hit");
  });
}

void run_throughput(Sim& s, Runner& r) {
  r.run("stream-throughput", [&] {
    const unsigned k = 8;
    const uint32_t a = s.g.addr(1, 3);
    s.issue(rd(a));
    std::vector<Req> requests;
    for (unsigned i = 0; i < k; ++i) requests.push_back(rd(a + 4 * (i % 4)));
    const uint64_t start = s.cycle();
    s.stream(requests);
    const unsigned expected = k + 1;
    s.require(s.cycle()-start == expected, "read stream duration"
        " got=" + std::to_string(s.cycle() - start) + " expected=" + std::to_string(expected));
  });
}

void run_read_turnover(Sim& s, Runner& r) {
  const auto a=s.g.addr(1,2), b=s.g.addr(s.g.assoc==2 ? 2 : 1,2);
  const auto c=s.g.addr(1,5), d=s.g.addr(s.g.assoc==2 ? 2 : 1,5);
  r.run("latency_turnover_matrix", [&] {
    for (auto x : {a,b,c,d}) s.issue(rd(x));
    // The last refill used way 1. Start in way 0, then change words, sets, ways and harts.
    std::vector<Req> q;
    for (unsigned n=0;n<32;++n) {
      const uint32_t line=std::array<uint32_t,4>{a,d,b,c}[n%4];
      q.push_back(rd(line+4*((n/4)%4),n%4));
    }
    auto begin=s.cycle(); auto out=s.stream(q);
    s.require(s.cycle()-begin == q.size()+1, "reading N cached words should take N+1 cycles");
    for (const auto& x : out) {
      s.require(x.latency == 2, "expected a two-cycle read hit");
      expect_mem(s, x, {}, "mixed hit");
    }
    for (const auto& req : {wr(a,0xa5a55a5a),lr(a,0),sc(a,0x12345678,0),sc(a,0,1)}) {
      auto x=s.issue(req); s.require(x.latency==(req.op==OP_SC && req.hart==1 ? 3u:4u),
          "slow hit latency changed");
    }
    for (auto op:kAmos) s.require(s.issue(amo(op,a,0x80000001)).latency==5,"AMO latency changed");
  });
  r.run("hold_event_conservation", [&] {
    s.issue(rd(a)); s.issue(rd(c));
    for (unsigned hold : {0u,1u,2u,3u,4u,37u}) s.held_pair(rd(a+4,1),rd(c+12,2),hold);
    s.held_pair(rd(a,3),rd(c,0),4,true);
    expect_mem(s,s.issue(rd(a)),{false},"reset invalidates held line");
  });
  r.run("slow_leg_poison_matrix", [&] {
    s.max_delays=true;
    s.issue(rd(a)); s.issue(rd(c));
    std::vector<Req> slow={wr(a+4,0xaabbccdd,5),lr(a+8,0),sc(a+8,0xcafebabe,0),sc(a,0,1)};
    for (auto op:kAmos) slow.push_back(amo(op,a+12,0x80000001,2));
    for (auto req:slow) s.stream({rd(c+4,3),req,rd(a+4,1),rd(c+8,2)});
    // Make a different partial write to each word. Check all 16 bytes on eviction.
    for (unsigned tag=3;tag<9;++tag) {
      auto x=s.g.addr(tag,2);
      auto miss=s.stream({rd(c),wr(x,0x10203040u+tag,5),rd(x),rd(c+12)});
      expect_mem(s,miss[1],tag==3 && s.g.assoc==2 ? std::initializer_list<bool>{false} :
          std::initializer_list<bool>{true,false},"dirty miss");
      for(unsigned w=0;w<4;++w) s.stream({rd(c+4),wr(x+4*w,0x91827364u+tag+w,uint8_t(1u<<w)),rd(x+4*w)});
      if(s.g.assoc==2) s.issue(rd(x));
    }
    // Read a missing line, then read it again as soon as the refill completes.
    for (unsigned tag=1;tag<5;++tag) {
      auto x=s.g.addr(tag,9);
      auto out=s.stream({rd(c),rd(x),rd(x+12),rd(c+8)});
      expect_mem(s,out[1],{false},"clean miss");
      s.require(out[2].latency==2,"read hit after refill");
    }
    unsigned miss_cases=0;
    std::vector<uint8_t> ops={OP_READ,OP_WRITE,OP_LR,OP_SC};
    ops.insert(ops.end(),kAmos.begin(),kAmos.end());
    for(bool dirty:{false,true}) for(auto op:ops) {
      s.reset(); s.max_delays=true;
      const auto target=s.g.addr(9,2);
      s.issue(rd(c));
      // SC's reservation survives eviction; all fillers use a different line.
      if(op==OP_SC) s.issue(lr(target,0));
      for(unsigned tag=1;tag<=s.g.assoc;++tag) {
        const auto fill=s.g.addr(tag,2);
        s.issue(rd(fill));
        if(dirty) for(unsigned w=0;w<4;++w)
          s.issue(wr(fill+4*w,0xa1b2c300u+tag+w,uint8_t(1u<<w)));
      }
      Req req{op,target+4,0x8091a2b3,5,0};
      auto out=s.stream({rd(c+4,3),req,rd(target+4,2),rd(c+8,1)});
      expect_mem(s,out[1],dirty ? std::initializer_list<bool>{true,false} :
                                std::initializer_list<bool>{false},"slow clean/dirty miss");
      if(op==OP_SC) s.require(!out[1].sc_fail,"SC reservation lost across eviction");
      s.require(out[2].latency==2,"slow miss followed by fast hit");
      ++miss_cases;
    }
  });
  r.run("lru_bank_route_turnover", [&] {
    for (auto x:{a,b,c,d}) s.issue(rd(x));
    s.stream({rd(b),rd(c),rd(a),rd(d),rd(a+12),rd(d+4)});
    auto conflict=s.issue(rd(s.g.addr(3,2))); expect_mem(s,conflict,{false},"conflict");
    if(s.g.assoc==2) {
      expect_mem(s,s.issue(rd(a)),{},"request N MRU preserved in own set");
      expect_mem(s,s.issue(rd(b)),{false},"request N LRU victim");
      expect_mem(s,s.issue(rd(s.g.addr(3,5))),{false},"other set conflict");
      expect_mem(s,s.issue(rd(d)),{},"other set MRU preserved");
      expect_mem(s,s.issue(rd(c)),{false},"other set LRU victim");
    }
  });
}

void run_write_turnover(Sim& s, Runner& r) {
  r.run("response_matrix", [&] {
    // Try all 15 previous operations with all 14 next operations. Repeat with the response held.
    std::vector<uint8_t> ops={OP_READ,OP_WRITE,OP_LR,OP_SC,OP_SC};
    ops.insert(ops.end(),kAmos.begin(),kAmos.end());
    for(unsigned oi=0;oi<=ops.size();++oi) for(unsigned ni=0;ni<ops.size();++ni)
      for(unsigned hold:{0u,3u}) {
        s.reset(); s.max_delays=true;
        const auto a=s.g.addr(1,2), b=s.g.addr(2,5);
        s.issue(rd(a));
        if(s.g.assoc==2) s.issue(rd(s.g.addr(7,5)));
        s.issue(rd(b));
        const bool miss=oi==ops.size();
        const uint8_t oldop=miss ? OP_READ:ops[oi];
        const auto oldaddr=miss ? s.g.addr(9,9):a;
        if(oi==3) s.issue(lr(oldaddr,0));
        if(ni==3) s.issue(lr(b,1));
        Req old{oldop,oldaddr,0x81234567,5,0};
        Req next{ops[ni],b+4,0x9abcdef0,10,1};
        auto out=s.w_pair(old,next,hold);
        const unsigned latency=next.op==OP_READ?2:next.op>=32?5:ni==4?3:4;
        s.require(out[1].latency==latency,"W next-op latency");
        expect_mem(s,out[1],{},"W next-op hit");
        if(ni==3 || ni==4) s.require(out[1].sc_fail==(ni==4),"W next SC reservation");
        if(oi==3 || oi==4) s.require(out[0].sc_fail==(oi==4),"W old SC reservation");
      }
  });
  r.run("invalid_offer", [&] {
    const auto a=s.g.addr(1,2), b=s.g.addr(2,5);
    s.issue(rd(a)); s.issue(rd(b));
    s.w_pair(rd(a,0),rd(b,1),37,true);
    s.w_pair(sc(a,0,2),rd(b,3),4,true);
  });
  r.run("response_boundaries", [&] {
    const auto a=s.g.addr(1,2), b=s.g.addr(2,5);
    for(bool dirty:{false,true}) for(auto op:{OP_READ,OP_WRITE,OP_LR,A_ADD}) {
      s.reset(); s.max_delays=true;
      if(s.g.assoc==2) s.issue(rd(s.g.addr(7,5)));
      s.issue(rd(b));
      for(unsigned tag=1;tag<=s.g.assoc;++tag) {
        auto x=s.g.addr(tag,2); s.issue(rd(x));
        if(dirty) for(unsigned w=0;w<4;++w) s.issue(wr(x+4*w,0x91827364+w,uint8_t(1u<<w)));
      }
      auto out=s.w_pair(wr(b,0x11223344),Req{op,s.g.addr(9,2),0x89abcdef,5,1},3);
      expect_mem(s,out[1],dirty ? std::initializer_list<bool>{true,
          false}:std::initializer_list<bool>{false},"W clean/dirty victim");
    }
    s.reset(); s.issue(rd(a));
    s.w_pair(wr(a,0xaabbccdd,5),rd(a),0);
    if(s.g.assoc==2) {
      const auto other=s.g.addr(2,2);
      s.issue(rd(other)); s.issue(rd(b));
      s.w_pair(rd(a),rd(b),3);
      expect_mem(s,s.issue(rd(s.g.addr(3,2))),{false},"W LRU conflict");
      expect_mem(s,s.issue(rd(a)),{},"W old MRU preserved");
      expect_mem(s,s.issue(rd(other)),{false},"W old LRU victim");
    }
    for(auto op:{OP_WRITE,OP_SC,A_ADD}) {
      s.reset(); s.issue(lr(a,1));
      if(op==OP_SC) s.issue(lr(a,0));
      auto out=s.w_pair(Req{op,a,0x13579bdf,15,0},sc(a,0xcafebabe,1),0);
      s.require(out[1].sc_fail,"W old write did not invalidate next SC");
    }
  });
}

Geometry parse_geometry(const std::string& cfg) {
  Geometry g;
  if (cfg == "default") return g;
  if (cfg == "small") {
    g.name = "small"; g.capacity = 512; g.sets = 16; g.idx_w = 4;
  } else if (cfg == "direct") {
    g.name = "direct"; g.capacity = 512; g.assoc = 1; g.sets = 32; g.idx_w = 5;
  } else if (cfg == "bank") {
    g.name = "bank"; g.banks = 4; g.bank_id = 2; g.idx_lo = 6;
  } else {
    throw std::runtime_error("unknown cache shape");
  }
  return g;
}

}  // namespace

int main(int argc, char** argv) {
  Verilated::threadContextp()->threads(1);
  Verilated::commandArgs(argc, argv);
  if (argc != 3 || std::string(argv[1]) != "--config") return 2;
  try {
    const std::string cfg = argv[2];
    const uint32_t seed = 0x43414348u;
    Geometry g = parse_geometry(cfg);

    std::cout << "CACHE-TB START config=" << g.name << " capacity=" << g.capacity
              << " assoc=" << g.assoc << " banks=" << g.banks
              << " bank_id=" << g.bank_id << " seed=" << seed << "\n";
    Sim sim(g, seed);
    Runner runner(sim);
    if (cfg == "default") {
      check_byte_writes(sim, runner);
      check_atomics(sim, runner);
      check_reservations(sim, runner);
      check_services(sim, runner);
      check_latencies(sim, runner);
      const unsigned n = 10000;
      runner.run("random-accesses", [&] { soak(sim, n, seed); });
    } else if (cfg == "small" || cfg == "direct") {
      check_fills(sim, runner);
      check_reservations(sim, runner);
      check_latencies(sim, runner);
      const unsigned n = 100000;
      runner.run("random-accesses", [&] { soak(sim, n, seed); });
    } else {
      const unsigned n = 10000;
      check_banked_addresses(sim, runner, n, seed);
    }
    run_throughput(sim, runner);
    run_read_turnover(sim,runner);
    run_write_turnover(sim,runner);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "CACHE-TB FATAL " << e.what() << "\n";
    return 2;
  }
}
