// Predict split 64-bit CSR reads and writes from clock and retirement edges.
#pragma once
#include <cstdint>
#include <deque>
#include <stdexcept>
#include "hart.h"

class CounterReads {
 public:
  static bool is_counter(uint32_t inst) {
    const unsigned csr = inst >> 20;
    return (inst & 127) == 0x73 && (inst & 0x3000) && (csr & ~0x82u) == 0xb00;
  }

  void sample(bool advance, uint32_t pc, uint32_t inst, uint64_t cycle, uint64_t retired, bool tick) {
    if (advance && is_counter(inst)) edges_.push_back({pc, inst, cycle, retired, tick});
  }

  bool prepare(mcore::Hart &hart, const mcore::DirectMem &mem, uint64_t commits,
               uint32_t writeback) {
    if (edges_.empty() || edges_.front().pc != hart.pc()) return false;
    const Edge edge = edges_.front();
    edges_.pop_front();
    uint32_t inst = 0;
    if (!mem.peek32(hart.pc(), &inst) || inst != edge.inst)
      throw std::runtime_error("counter instruction at execute differs from model memory");
    unsigned csr = inst >> 20;
    bool retired = csr & 2;
    // Count older instructions still in the memory and writeback stages.
    if (retired) {
      const uint64_t lag = commits - edge.retired;
      if (lag > 2) throw std::runtime_error("more than two older instructions at minstret read");
      if ((inst >> 7) & 31u) retirement_lags |= 1u << lag;
    }
    unsigned shift = (csr & 0x80) ? 32 : 0;
    uint64_t stamp = retired ? edge.retired : edge.cycle;
    uint64_t &offset = offsets_[retired];
    uint64_t value = offset + stamp;
    uint64_t alternate = alternate_retired_offset_ + stamp;
    // If a low-half write coincides with retirement at 0xffffffff, minstreth may gain a carry.
    // Keep both predictions until a high-half read distinguishes them. See docs/known-problems.md.
    if (retired && shift && ((inst >> 7) & 31u)) {
      if (writeback == uint32_t(alternate >> 32)) value = alternate;
      alternate = value;
      offset = alternate_retired_offset_ = value - stamp;
    }
    unsigned base = retired ? 0xb02 : 0xb00;
    hart.set_csr(base, value);
    hart.set_csr(base + 0x80, value >> 32);
    unsigned op = (inst >> 12) & 3, rs = (inst >> 15) & 31;
    if (op != 1 && !rs) return true;
    uint32_t operand = (inst & 0x4000) ? rs : hart.x(rs);
    unsigned tick = retired ? edge.tick : 1;
    auto after_write = [&](uint64_t before, bool carry) {
      uint32_t old = before >> shift;
      uint32_t written = op == 1 ? operand : op == 2 ? old | operand : old & ~operand;
      if (shift) return (uint64_t(written) << 32) | uint32_t(before + tick);
      uint32_t high = before >> 32;
      if (carry && tick && uint32_t(before) == UINT32_MAX) ++high;
      return (uint64_t(high) << 32) | written;
    };
    offset = after_write(value, !retired) - (stamp + tick);
    if (retired) alternate_retired_offset_ = after_write(alternate, true) - (stamp + tick);
    return true;
  }

  unsigned retirement_lags = 0;

 private:
  struct Edge {
    uint32_t pc, inst;
    uint64_t cycle, retired;
    bool tick;
  };
  std::deque<Edge> edges_;
  uint64_t offsets_[2]{};
  uint64_t alternate_retired_offset_ = 0;
};
