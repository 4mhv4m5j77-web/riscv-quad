// Sample pipeline stages before each clock edge for forwarding and decode checks.
#ifndef ISA_EXT_MONITOR_H
#define ISA_EXT_MONITOR_H
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#if defined(ISA_EXT_CORE)
#include "Vcore___024root.h"
#elif defined(ISA_EXT_SOC)
#include "Vsoc_single___024root.h"
#else
#include "Vsoc_mcore___024root.h"
#endif
namespace isa_ext {
inline std::ofstream &stream() {
  static std::ofstream out = [] {
    std::ofstream file;
    if (const char *path = std::getenv("ISA_EXT_EVENTS")) {
      file.open(path);
      if (!file) throw std::runtime_error("cannot open pipeline event log");
    }
    return file;
  }();
  return out;
}

template<class... T>
void emit(std::ofstream &out, T... values) {
  ((out << uint64_t(values) << ' '), ...);
  out << '\n';
}
#define ISA_FIELDS(F,H) emit(out,cycle,H,F(d_advance),F(pc_D),F(inst_D),F(val_X),F(pc_X),F(inst_X), \
    F(val_M),F(pc_M),F(inst_M),F(val_W),F(pc_W),F(inst_W),F(stall_X),F(stall_M),F(x_trap_take), \
    F(x_trap_cause),F(squash_D),F(redirect_D_pulse),F(load_use),F(op0_X),F(op1_X),F(b_X),F(b_fn_X), \
    F(commit_val),F(commit_pc),F(commit_inst),F(commit_wen),F(commit_waddr),F(commit_wdata), \
    F(val_D),F(x_mret_take))
#if defined(ISA_EXT_CORE)
inline void sample(Vcore___024root* r, uint64_t cycle) {
  auto &out = stream();
  if (!out.is_open()) return;
#define F(n) r->core__DOT__##n
 ISA_FIELDS(F,0);
#undef F
}
#elif defined(ISA_EXT_SOC)
inline void sample(Vsoc_single___024root* r, uint64_t cycle) {
  auto &out = stream();
  if (!out.is_open()) return;
#define F(n) r->soc_single__DOT__u_core__DOT__##n
 ISA_FIELDS(F,0);
#undef F
}
#else
inline void sample(Vsoc_mcore___024root* r, uint64_t cycle) {
  auto &out = stream();
  if (!out.is_open()) return;
#define F(n) r->soc_mcore__DOT__g_core__BRA__0__KET____DOT__u_core__DOT__##n
 ISA_FIELDS(F,0);
#undef F
#define F(n) r->soc_mcore__DOT__g_core__BRA__1__KET____DOT__u_core__DOT__##n
 ISA_FIELDS(F,1);
#undef F
#define F(n) r->soc_mcore__DOT__g_core__BRA__2__KET____DOT__u_core__DOT__##n
 ISA_FIELDS(F,2);
#undef F
#define F(n) r->soc_mcore__DOT__g_core__BRA__3__KET____DOT__u_core__DOT__##n
 ISA_FIELDS(F,3);
#undef F
}
#endif
#undef ISA_FIELDS
}
#endif
