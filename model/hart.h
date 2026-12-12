// Register and reservation state of a model hart.
#ifndef MCORE_MODEL_HART_H
#define MCORE_MODEL_HART_H

#include <array>
#include <cstdint>
#include <iosfwd>
#include <string>

#include "common.h"
#include "csr.h"
#include "mem.h"
#include "step_observation.h"

namespace mcore {

struct StepResult {
  bool retired = false;
  bool trapped = false;
  TrapCause cause = TrapCause::IllegalInst;
  uint32_t pc = 0;
  uint32_t inst = 0;
  int rd = -1;
  uint32_t rd_value = 0;
};

class Hart {
 public:
  explicit Hart(uint32_t hart_id = 0);

  StepResult step(MemPort &mem, std::ostream *trace = nullptr, uint32_t levels = 0);
  // Complete an instruction already admitted to the pipeline. mip samples the pins in X.
  StepResult execute(MemPort &mem, uint32_t levels, std::ostream *trace = nullptr);
  uint32_t interrupt_cause(uint32_t levels);
  void reset(uint32_t pc_value = 0);
  void set_pc(uint32_t value) { pc_ = value; }
  uint32_t pc() const { return pc_; }
  uint32_t x(unsigned idx) const { return regs_[idx]; }
  void set_x(unsigned idx, uint32_t value);
  uint32_t csr(uint16_t addr) const { return csrs_.read_raw(addr); }
  void set_csr(uint16_t addr, uint32_t value) { csrs_.write_raw(addr, value); }
  uint64_t mcycle() const { return csrs_.mcycle(); }
  uint64_t minstret() const { return csrs_.minstret(); }
  const StepObservation &last_observation() const { return last_observation_; }

 private:
  struct CoreReservation {
    bool armed = false;
    uint32_t line = 0;
  };

  void write_reg(unsigned rd, uint32_t value, StepResult *result);
  StepResult trap(uint32_t pc, uint32_t inst, TrapCause cause, std::ostream *trace);
  void disarm_reservation();
  bool check_target(uint32_t target, uint32_t pc, uint32_t inst, StepResult *result, std::ostream *trace);
  void record_observation(const StepResult &result, bool has_mem_op = false,
                          const StepMemOp &mem_op = {});

  uint32_t hart_id_;
  std::array<uint32_t, 32> regs_;
  uint32_t pc_ = 0;
  CsrFile csrs_;
  CoreReservation core_res_;
  StepObservation last_observation_;
};

}  // namespace mcore

#endif
