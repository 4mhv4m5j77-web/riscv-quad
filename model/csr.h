// Machine CSR state for one model hart.
#ifndef MCORE_MODEL_CSR_H
#define MCORE_MODEL_CSR_H

#include <cstdint>

#include "common.h"

namespace mcore {

class CsrFile {
 public:
  explicit CsrFile(uint32_t hart_id);

  void set_levels(uint32_t levels) { mip_ = levels & 0x888; }
  uint32_t interrupt_cause() const;
  bool can_read(uint16_t addr) const;
  bool can_write(uint16_t addr) const;
  uint32_t read_raw(uint16_t addr) const;
  void write_raw(uint16_t addr, uint32_t value);
  void on_trap(uint32_t pc, TrapCause cause);
  uint32_t on_mret();

  uint64_t mcycle() const { return mcycle_; }
  uint64_t minstret() const { return minstret_; }
  void increment_retired(bool wrote_minstret);

 private:
  uint32_t hart_id_;
  uint32_t mstatus_ = 0x00001800u;
  uint32_t mie_ = 0, mip_ = 0;
  uint32_t mtvec_ = 0;
  uint32_t mepc_ = 0;
  uint32_t mcause_ = 0;
  uint32_t mscratch_ = 0;
  uint64_t mcycle_ = 0;
  uint64_t minstret_ = 0;
};

}  // namespace mcore

#endif
