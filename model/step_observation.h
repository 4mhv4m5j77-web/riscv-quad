// Register and memory effects of one model instruction.
#ifndef MCORE_MODEL_STEP_OBSERVATION_H
#define MCORE_MODEL_STEP_OBSERVATION_H

#include <cstdint>

namespace mcore {

struct StepMemOp {
  bool is_store = false;
  uint32_t addr = 0;
  uint32_t wdata = 0;
  uint32_t wstrb = 0;
};

struct StepObservation {
  uint32_t pc = 0;
  uint32_t inst = 0;
  bool retired = false;
  bool rd_wen = false;
  uint8_t rd = 0;
  uint32_t wdata = 0;
  bool has_mem_op = false;
  StepMemOp mem_op;
};

}  // namespace mcore

#endif
