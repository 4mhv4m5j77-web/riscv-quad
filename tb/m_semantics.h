// Single-instruction model reference for multiplier and divider unit tests.
#ifndef MCORE_TB_M_SEMANTICS_H
#define MCORE_TB_M_SEMANTICS_H

#include <cassert>
#include <cstdint>

#include "hart.h"
#include "mem.h"

namespace mcore_tb {

class ModelMReference {
 public:
  uint32_t result(bool divide, uint8_t fn, uint32_t a, uint32_t b) {
    // Reuse the model's 256 MiB of memory and reset the hart between cases.
    hart_.reset(0);
    hart_.set_x(1, a);
    hart_.set_x(2, b);
    const uint32_t funct3 = divide ? (4u + fn) : fn;
    const uint32_t inst = (1u << 25) | (2u << 20) | (1u << 15) |
                          (funct3 << 12) | (3u << 7) | 0x33u;
    assert(mem_.poke32(0, inst));
    const mcore::StepResult step = hart_.step(mem_);
    assert(step.retired && !step.trapped && step.rd == 3);
    return hart_.x(3);
  }

 private:
  mcore::DirectMem mem_;
  mcore::Hart hart_{0};
};

}  // namespace mcore_tb

#endif
