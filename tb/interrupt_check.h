// Sample mip in execute. Check the decode interlocks and CSR trap port before the clock edge.
#pragma once
#include "hart.h"
#include <deque>
#include <stdexcept>

struct InterruptCheck {
  struct Read { unsigned pc, levels; };
  std::deque<Read> reads;
  struct Write { unsigned pc, inst, operand; };
  std::deque<Write> writes;
  mcore::CsrFile enables{0};
  unsigned entries = 0, saved_pc = 0, saved_cause = 0, saved_status = 0;
  bool after_entry = false;

  void check_entry(unsigned mepc, unsigned cause, unsigned status) {
    if (after_entry && (mepc != saved_pc || cause != saved_cause || status != saved_status))
      throw std::runtime_error("FAIL saved interrupt PC, cause or status");
    after_entry = false;
  }

  void sample(mcore::Hart &hart, mcore::DirectMem &mem, unsigned levels,
              bool d, unsigned pc, bool admit, bool x, unsigned xpc, unsigned inst,
              unsigned operand, bool advance, bool m, bool w, bool trap, unsigned cause) {
    bool csr = (inst & 127) == 0x73 && (inst & 0x3000);
    unsigned op = (inst >> 12) & 3, reg = inst >> 20;
    bool writing = csr && (op == 1 || ((inst >> 15) & 31));
    enables.set_levels(levels);
    unsigned wanted = enables.interrupt_cause();
    if (admit && (wanted || (x && writing)))
      throw std::runtime_error("FAIL decode advanced during interrupt or CSR write");
    bool entry = wanted && d && !x && !m && !w;
    if (entry != (trap && (cause >> 31)) || (entry && cause != wanted))
      throw std::runtime_error("FAIL interrupt entry clock or cause at decode PC " + std::to_string(pc));
    if (entry) {
      if (hart.pc() != pc || hart.interrupt_cause(levels) != wanted)
        throw std::runtime_error("FAIL interrupt at wrong architectural boundary");
      auto result = hart.step(mem, nullptr, levels);
      if (!result.trapped || uint32_t(result.cause) != wanted)
        throw std::runtime_error("FAIL model interrupt entry");
      after_entry = true;
      saved_pc = hart.csr(0x341);
      saved_cause = hart.csr(0x342);
      saved_status = hart.csr(0x300);
      ++entries;
    }
    if (trap) enables.on_trap(pc, static_cast<mcore::TrapCause>(cause));
    else if (advance && inst == 0x30200073) enables.on_mret();
    else if (advance && csr) {
      if (reg == 0x344) reads.push_back({xpc, levels});
      if (writing && (reg == 0x304 || reg == 0x300)) {
        writes.push_back({xpc, inst, operand});
        unsigned old = enables.read_raw(reg);
        enables.write_raw(reg, op == 1 ? operand : op == 2 ? old | operand : old & ~operand);
      }
    }
  }

  unsigned execute_levels(const mcore::Hart &hart) {
    unsigned pc = hart.pc();
    if (!writes.empty() && writes.front().pc == pc) {
      auto wr = writes.front();
      writes.pop_front();
      unsigned rs = (wr.inst >> 15) & 31;
      if (wr.operand != ((wr.inst & 0x4000) ? rs : hart.x(rs)))
        throw std::runtime_error("FAIL CSR source differs from architectural operand");
    }
    if (reads.empty() || reads.front().pc != pc) return 0;
    unsigned levels = reads.front().levels;
    reads.pop_front();
    return levels;
  }
};

// F names signals inside one core. trap_en and trap_cause are the actual CSR write port.
#define SAMPLE_INTERRUPTS(check, hart, mem, levels, F) \
  (check).check_entry(F(csr_mepc_out), F(u_csr__DOT__mcause_r), F(u_csr__DOT__mstatus_val)); \
  (check).sample(hart, mem, levels, F(val_D), F(pc_D), F(d_advance), F(val_X), F(pc_X), F(inst_X), \
                 F(csr_wdata_X), F(x_advance), F(val_M), F(val_W), \
                 F(u_csr__DOT__trap_en), F(u_csr__DOT__trap_cause))
