// Count hardware retirements by PC so the linked ELF supplies the mnemonic.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>

class InstructionCounts {
 public:
  void retire(uint32_t pc, uint32_t inst, uint32_t data) {
    if (!enabled_) return;
    ++counts_[pc];
    // The random trap handler reads mcause once on entry and verifies the fault PC.
    if ((inst & 0xfffff07f) == 0x34202073) ++causes_[data];
  }

  ~InstructionCounts() {
    for (const auto &row : counts_)
      std::cout << "pc-count " << row.first << ' ' << row.second << '\n';
    for (const auto &row : causes_)
      std::cout << "handler mcause=" << row.first << " count=" << row.second << '\n';
  }

 private:
  bool enabled_ = std::getenv("TEST_INSTRUCTION_COUNTS") != nullptr;
  std::map<uint32_t, uint64_t> counts_, causes_;
};
