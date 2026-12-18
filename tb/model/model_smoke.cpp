// Exercise model traps, device reads, reservations, CSRs and ELF loading.
#include <cassert>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../model/elf.h"
#include "../../model/hart.h"

using mcore::DirectMem;
using mcore::Hart;
using mcore::TrapCause;

namespace {

uint32_t r(unsigned funct7, unsigned rs2, unsigned rs1, unsigned funct3, unsigned rd, unsigned op) {
  return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | (rd << 7) | op;
}
uint32_t i(int imm, unsigned rs1, unsigned funct3, unsigned rd, unsigned op) {
  return ((static_cast<uint32_t>(imm) & 0xFFFu) << 20) | (rs1 << 15) | (funct3 << 12) | (rd << 7) | op;
}
uint32_t s(int imm, unsigned rs2, unsigned rs1, unsigned funct3) {
  const uint32_t u = static_cast<uint32_t>(imm) & 0xFFFu;
  return ((u >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | ((u & 0x1Fu) << 7) | 0x23u;
}
uint32_t b(int imm, unsigned rs2, unsigned rs1, unsigned funct3) {
  const uint32_t u = static_cast<uint32_t>(imm) & 0x1FFFu;
  return ((u >> 12) << 31) | (((u >> 5) & 0x3Fu) << 25) | (rs2 << 20) | (rs1 << 15) |
         (funct3 << 12) | (((u >> 1) & 0xFu) << 8) | (((u >> 11) & 1u) << 7) | 0x63u;
}
uint32_t jal(unsigned rd, int imm) {
  const uint32_t u = static_cast<uint32_t>(imm) & 0x1FFFFFu;
  return ((u >> 20) << 31) | (((u >> 1) & 0x3FFu) << 21) | (((u >> 11) & 1u) << 20) |
         (((u >> 12) & 0xFFu) << 12) | (rd << 7) | 0x6Fu;
}
uint32_t csr(unsigned funct3, unsigned csr, unsigned rs1_or_zimm, unsigned rd) {
  return (csr << 20) | (rs1_or_zimm << 15) | (funct3 << 12) | (rd << 7) | 0x73u;
}
uint32_t amo(unsigned funct5, unsigned rs2, unsigned rs1, unsigned rd) {
  return (funct5 << 27) | (rs2 << 20) | (rs1 << 15) | (2u << 12) | (rd << 7) | 0x2Fu;
}
uint32_t fence(unsigned fm, unsigned pred, unsigned succ, unsigned rs1, unsigned rd) {
  return (fm << 28) | (pred << 24) | (succ << 20) | (rs1 << 15) | (rd << 7) | 0x0Fu;
}

void put(DirectMem &mem, uint32_t addr, uint32_t inst) { assert(mem.poke32(addr, inst)); }

uint32_t peek(DirectMem &mem, uint32_t addr) {
  uint32_t value = 0;
  assert(mem.peek32(addr, &value));
  return value;
}

void expect_trap(uint32_t inst, TrapCause cause, uint32_t pc = 0) {
  DirectMem mem;
  Hart h(0);
  h.reset(pc);
  h.set_csr(0x305, 0x100);
  if (pc < mcore::kBootSize) {
    put(mem, pc, inst);
  }
  const auto sr = h.step(mem);
  if (!sr.trapped) {
    std::cerr << "expected trap pc=0x" << mcore::hex32(pc) << " inst=0x" << mcore::hex32(inst)
              << " cause=" << static_cast<uint32_t>(cause) << "\n";
  }
  assert(sr.trapped);
  assert(sr.cause == cause);
  assert(h.csr(0x341) == (pc & ~3u));
  assert(h.csr(0x342) == static_cast<uint32_t>(cause));
  assert(h.csr(0x343) == 0);
  assert(h.pc() == 0x100);
}

void trap_tests() {
  expect_trap(jal(1, 2), TrapCause::InstAddrMisaligned);
  expect_trap(0, TrapCause::InstAccessFault, mcore::kPeriphBase);
  expect_trap(0xFFFFFFFFu, TrapCause::IllegalInst);
  expect_trap(0x00100073u, TrapCause::Breakpoint);
  expect_trap(i(1, 1, 2, 2, 0x03), TrapCause::LoadAddrMisaligned);
  expect_trap(s(1, 2, 1, 2), TrapCause::StoreAddrMisaligned);
  expect_trap(0x00000073u, TrapCause::EcallM);

  DirectMem mem;
  Hart h(0);
  h.reset(0);
  h.set_csr(0x305, 0x100);
  h.set_x(1, 0x00010000u);
  put(mem, 0, i(0, 1, 2, 2, 0x03));
  auto sr = h.step(mem);
  assert(sr.trapped && sr.cause == TrapCause::LoadAccessFault);
  h.reset(0);
  h.set_csr(0x305, 0x100);
  h.set_x(1, 0x00010000u);
  put(mem, 0, s(0, 2, 1, 2));
  sr = h.step(mem);
  assert(sr.trapped && sr.cause == TrapCause::StoreAccessFault);
  h.reset(0);
  h.set_csr(0x305, 0x100);
  h.set_x(1, mcore::kDdrBase + 1);
  put(mem, 0, amo(0x02, 0, 1, 2));
  sr = h.step(mem);
  assert(sr.trapped && sr.cause == TrapCause::LoadAddrMisaligned);
  h.reset(0);
  h.set_csr(0x305, 0x100);
  h.set_x(1, mcore::kPeriphBase);
  put(mem, 0, amo(0x02, 0, 1, 2));
  sr = h.step(mem);
  assert(sr.trapped && sr.cause == TrapCause::LoadAccessFault);
  h.reset(0);
  h.set_csr(0x305, 0x100);
  h.set_x(1, mcore::kPeriphBase);
  put(mem, 0, amo(0x03, 2, 1, 3));
  sr = h.step(mem);
  assert(sr.trapped && sr.cause == TrapCause::StoreAccessFault);
}

void fence_system_tests() {
  DirectMem mem;
  Hart h(0);
  h.reset(0);
  h.set_x(31, 0xA5A5A5A5u);
  put(mem, 0, fence(8, 3, 3, 0, 0));
  put(mem, 4, fence(0xE, 0xA, 0xB, 31, 31));
  put(mem, 8, 0x10500073u);
  auto sr = h.step(mem);
  assert(sr.retired && h.pc() == 4);
  sr = h.step(mem);
  assert(sr.retired && h.pc() == 8 && h.x(31) == 0xA5A5A5A5u);
  sr = h.step(mem);
  assert(sr.retired && h.pc() == 12);

  expect_trap(0x0000100Fu, TrapCause::IllegalInst);
  const uint32_t exact_system[] = {0x00000073u, 0x00100073u, 0x30200073u, 0x10500073u};
  for (uint32_t inst : exact_system) {
    expect_trap(inst | (1u << 7), TrapCause::IllegalInst);
    expect_trap(inst | (1u << 15), TrapCause::IllegalInst);
  }
}

void arithmetic_branch_tests() {
  DirectMem mem;
  Hart h(0);
  h.reset(0);
  put(mem, 0, i(5, 0, 0, 1, 0x13));
  put(mem, 4, i(7, 0, 0, 2, 0x13));
  put(mem, 8, r(0, 2, 1, 0, 3, 0x33));
  put(mem, 12, b(8, 3, 0, 1));
  put(mem, 16, i(1, 0, 0, 4, 0x13));
  put(mem, 20, i(2, 0, 0, 4, 0x13));
  for (int n = 0; n < 5; ++n) {
    h.step(mem);
  }
  assert(h.x(3) == 12);
  assert(h.x(4) == 2);
}

void m_edge_tests() {
  DirectMem mem;
  Hart h(0);
  h.reset(0);
  h.set_x(1, 0x80000000u);
  h.set_x(2, 0xFFFFFFFFu);
  h.set_x(3, 0);
  put(mem, 0, r(1, 3, 1, 4, 4, 0x33));
  put(mem, 4, r(1, 2, 1, 4, 5, 0x33));
  put(mem, 8, r(1, 3, 1, 6, 6, 0x33));
  put(mem, 12, r(1, 2, 1, 6, 7, 0x33));
  put(mem, 16, r(1, 2, 1, 1, 8, 0x33));
  for (int n = 0; n < 5; ++n) {
    h.step(mem);
  }
  assert(h.x(4) == 0xFFFFFFFFu);
  assert(h.x(5) == 0x80000000u);
  assert(h.x(6) == 0x80000000u);
  assert(h.x(7) == 0);
  assert(h.x(8) == 0);
}

void amo_lrsc_tests() {
  DirectMem mem(nullptr, 2u);
  Hart h0(0), h1(1);
  const uint32_t a = mcore::kDdrBase;
  const uint32_t baddr = mcore::kDdrBase + 0x20;
  assert(mem.poke32(a, 0x11111111u));
  assert(mem.poke32(baddr, 0x22222222u));
  h0.reset(0);
  h1.reset(0x100);
  h0.set_x(1, a);
  h1.set_x(1, a);
  h0.set_x(2, 0xAAAA5555u);
  h1.set_x(2, 0xBBBB6666u);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, amo(0x03, 2, 1, 6));
  put(mem, 0x100, amo(0x02, 0, 1, 5));
  put(mem, 0x104, amo(0x03, 2, 1, 6));
  h0.step(mem);
  h1.step(mem);
  h0.step(mem);
  h1.step(mem);
  assert(h0.x(6) == 0);
  assert(h1.x(6) == 1);
  assert(peek(mem, a) == 0xAAAA5555u);

  assert(mem.poke32(a, 1));
  h0.reset(0);
  h0.set_x(1, a);
  h0.set_x(2, 3);
  const unsigned ops[] = {0x01, 0x00, 0x04, 0x0C, 0x08, 0x10, 0x14, 0x18, 0x1C};
  for (unsigned idx = 0; idx < 9; ++idx) {
    put(mem, idx * 4u, amo(ops[idx], 2, 1, 10 + idx));
  }
  for (int n = 0; n < 9; ++n) {
    h0.step(mem);
  }
  assert(h0.x(10) == 1);
  assert(h0.x(11) == 3);
  assert(h0.x(12) == 6);
  assert(h0.x(13) == 5);
  assert(h0.x(14) == 1);
  assert(h0.x(15) == 3);
  assert(h0.x(16) == 3);
  assert(h0.x(17) == 3);
  assert(h0.x(18) == 3);

  assert(mem.poke32(a, 0x10));
  assert(mem.poke32(baddr, 0x20));
  h0.reset(0);
  h1.reset(0x100);
  h0.set_x(1, a);
  h0.set_x(2, baddr);
  h0.set_x(3, 0x99);
  h1.set_x(1, a);
  h1.set_x(3, 0x88);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, amo(0x02, 0, 2, 6));
  put(mem, 8, amo(0x03, 3, 1, 7));
  put(mem, 0x100, amo(0x02, 0, 1, 5));
  put(mem, 0x104, amo(0x03, 3, 1, 6));
  h0.step(mem);
  h0.step(mem);
  h1.step(mem);
  h0.step(mem);
  h1.step(mem);
  assert(h0.x(7) == 1);
  assert(h1.x(6) == 0);
  assert(peek(mem, a) == 0x88);

  assert(mem.poke32(a, 0x55));
  h0.reset(0);
  h0.set_x(1, a);
  h0.set_x(2, baddr);
  h0.set_x(3, 0x66);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, s(0, 3, 2, 2));
  put(mem, 8, amo(0x03, 3, 1, 6));
  h0.step(mem);
  h0.step(mem);
  h0.step(mem);
  assert(h0.x(6) == 1);
  assert(peek(mem, a) == 0x55);

  // A reservation covers all words in its line.
  const uint32_t same_line_word = a + 4u;
  assert(mem.poke32(a, 0x10101010u));
  assert(mem.poke32(same_line_word, 0x20202020u));
  h0.reset(0);
  h0.set_x(1, a);
  h0.set_x(2, same_line_word);
  h0.set_x(3, 0x30303030u);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, amo(0x03, 3, 2, 6));
  h0.step(mem);
  h0.step(mem);
  assert(h0.x(6) == 0);
  assert(peek(mem, a) == 0x10101010u);
  assert(peek(mem, same_line_word) == 0x30303030u);

  // Another hart's plain store to any word in the line invalidates the bank entry.
  assert(mem.poke32(a, 0x11110000u));
  assert(mem.poke32(same_line_word, 0x22220000u));
  h0.reset(0);
  h1.reset(0x100);
  h0.set_x(1, a);
  h0.set_x(3, 0xAAAA0000u);
  h1.set_x(1, same_line_word);
  h1.set_x(3, 0xBBBB0000u);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, amo(0x03, 3, 1, 6));
  put(mem, 0x100, s(0, 3, 1, 2));
  h0.step(mem);
  h1.step(mem);
  h0.step(mem);
  assert(h0.x(6) == 1);
  assert(peek(mem, a) == 0x11110000u);
  assert(peek(mem, same_line_word) == 0xBBBB0000u);

  // An AMO from another hart has the same invalidation effect.
  assert(mem.poke32(a, 0x12340000u));
  assert(mem.poke32(same_line_word, 1u));
  h0.reset(0);
  h1.reset(0x100);
  h0.set_x(1, a);
  h0.set_x(3, 0x56780000u);
  h1.set_x(1, same_line_word);
  h1.set_x(2, 1u);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, amo(0x03, 3, 1, 6));
  put(mem, 0x100, amo(0x00, 2, 1, 7));
  h0.step(mem);
  h1.step(mem);
  h0.step(mem);
  assert(h1.x(7) == 1u && peek(mem, same_line_word) == 2u);
  assert(h0.x(6) == 1 && peek(mem, a) == 0x12340000u);

  // A failed SC clears the core reservation, so the next SC must also fail.
  put(mem, 8, amo(0x03, 3, 1, 7));
  h0.step(mem);
  assert(h0.x(7) == 1 && peek(mem, a) == 0x12340000u);

  // A faulting SC leaves both reservations intact. The handler can still use SC on the line.
  assert(mem.poke32(a, 0xCAFEBABEu));
  h0.reset(0);
  h0.set_csr(0x305, 0x100);
  h0.set_x(1, a);
  h0.set_x(2, 0x00010000u);
  h0.set_x(3, 0x0BADF00Du);
  h0.set_x(6, 0xDEADBEEFu);
  put(mem, 0, amo(0x02, 0, 1, 5));
  put(mem, 4, amo(0x03, 3, 2, 6));
  put(mem, 0x100, amo(0x03, 3, 1, 7));
  h0.step(mem);
  const auto fault = h0.step(mem);
  assert(fault.trapped && fault.cause == TrapCause::StoreAccessFault);
  h0.step(mem);
  assert(h0.x(6) == 0xDEADBEEFu);
  assert(h0.x(7) == 0u && peek(mem, a) == 0x0BADF00Du);
}

void csr_counter_tests() {
  DirectMem mem;
  Hart h(0);
  h.reset(0);
  h.set_x(1, 0xFFFFFFFFu);
  put(mem, 0, csr(1, 0x300, 1, 2));
  put(mem, 4, csr(2, 0x300, 0, 3));
  put(mem, 8, csr(1, 0x305, 1, 0));
  put(mem, 12, csr(2, 0x305, 0, 4));
  put(mem, 16, csr(1, 0x341, 1, 0));
  put(mem, 20, csr(2, 0x341, 0, 5));
  put(mem, 24, csr(1, 0x343, 1, 0));
  put(mem, 28, csr(2, 0x343, 0, 6));
  for (int n = 0; n < 8; ++n) {
    h.step(mem);
  }
  assert((h.x(3) & ~((1u << 3) | (1u << 7) | (3u << 11))) == 0);
  assert((h.x(3) & (3u << 11)) == (3u << 11));
  assert((h.x(4) & 3u) == 0);
  assert((h.x(5) & 3u) == 0);
  assert(h.x(6) == 0);

  put(mem, 32, csr(2, 0x301, 0, 7));
  put(mem, 36, csr(1, 0x301, 1, 8));
  put(mem, 40, csr(2, 0x301, 0, 9));
  h.step(mem);
  h.step(mem);
  h.step(mem);
  assert(h.x(7) == 0x40001101u);
  assert(h.x(8) == 0x40001101u);
  assert(h.x(9) == 0x40001101u);

  expect_trap(csr(1, 0xF14, 1, 0), TrapCause::IllegalInst);
  expect_trap(csr(1, 0xF11, 1, 0), TrapCause::IllegalInst);

  DirectMem mem2;
  Hart hc(0);
  hc.reset(0);
  hc.set_x(1, 10);
  put(mem2, 0, csr(1, 0xB02, 1, 0));
  put(mem2, 4, i(1, 0, 0, 2, 0x13));
  put(mem2, 8, csr(2, 0xB02, 0, 3));
  hc.step(mem2);
  assert(hc.minstret() == 10);
  hc.step(mem2);
  hc.step(mem2);
  assert(hc.x(3) == 11);
  assert(hc.mcycle() == 3);
  assert(mem2.load(0, mcore::kPeriphCtrlBase + 0x10, mcore::MemSize::Word).value == 3);
  assert(mem2.load(0, mcore::kPeriphCtrlBase + 0x14, mcore::MemSize::Word).value == 0);

  hc.set_x(1, 0xffffffffu);
  put(mem2, 12, csr(1, 0xB02, 1, 0));
  put(mem2, 16, csr(1, 0xB02, 0, 0));
  put(mem2, 20, csr(2, 0xB82, 0, 3));
  for (int n = 0; n < 3; ++n) assert(hc.step(mem2).retired);
  assert(hc.x(3) == 0);
}

void interrupt_tests() {
  DirectMem mem;
  put(mem, 0, csr(2, 0x344, 0, 1));
  put(mem, 0x100, 0x30200073);  // mret
  for (unsigned levels : {0u, 8u, 128u, 136u, 2048u, 2056u, 2176u, 2184u}) {
    for (unsigned enable : {0u, 8u, 128u, 136u, 2048u, 2056u, 2176u, 2184u}) {
      Hart h;
      h.set_csr(0x304, enable);
      h.set_csr(0x305, 0x100);
      assert(h.step(mem, nullptr, levels).retired && h.x(1) == levels);
      h.set_pc(0);
      h.set_csr(0x300, 8);
      auto step = h.step(mem, nullptr, levels);
      unsigned pending = enable & levels;
      if (!pending) {
        assert(step.retired && h.x(1) == levels);
      } else {
        unsigned cause = pending & 2048 ? 11 : pending & 8 ? 3 : 7;
        assert(step.trapped && uint32_t(step.cause) == (0x80000000 | cause));
        assert(h.pc() == 0x100 && h.csr(0x341) == 0 && h.csr(0x300) == 0x1880);
        assert(h.step(mem, nullptr, levels).retired && h.pc() == 0);
        assert(h.step(mem, nullptr, levels).trapped);
      }
    }
  }
}

void csr_corner_tests() {
  DirectMem mem;
  Hart h(0);
  h.reset(0);
  h.set_x(1, 0xFFFFFFFFu);

  // Writes to mie and mip are legal. Only the three interrupt enables are writable.
  put(mem, 0, csr(1, 0x304, 1, 2));
  put(mem, 4, csr(2, 0x304, 0, 3));
  put(mem, 8, csr(1, 0x344, 1, 4));
  put(mem, 12, csr(2, 0x344, 0, 5));
  for (int n = 0; n < 4; ++n) h.step(mem);
  assert(h.x(2) == 0 && h.x(3) == 0x888 && h.x(4) == 0 && h.x(5) == 0);

  // A zero mask leaves the CSR unchanged, so it is legal even on a read-only CSR.
  put(mem, 16, csr(2, 0xF11, 0, 6));
  put(mem, 20, csr(3, 0xF12, 0, 7));
  put(mem, 24, csr(6, 0xF13, 0, 8));
  put(mem, 28, csr(7, 0xF14, 0, 9));
  h.set_csr(0x340, 0xA5A55A5Au);
  put(mem, 32, csr(2, 0x340, 0, 10));
  put(mem, 36, csr(7, 0x340, 0, 11));
  for (int n = 0; n < 6; ++n) {
    const auto sr = h.step(mem);
    assert(sr.retired && !sr.trapped);
  }
  assert(h.x(6) == 0 && h.x(7) == 0 && h.x(8) == 0 && h.x(9) == 0);
  assert(h.x(10) == 0xA5A55A5Au && h.x(11) == 0xA5A55A5Au);
  assert(h.csr(0x340) == 0xA5A55A5Au);

  expect_trap(csr(1, 0xF11, 1, 0), TrapCause::IllegalInst);
  expect_trap(csr(1, 0xF12, 1, 0), TrapCause::IllegalInst);
  expect_trap(csr(1, 0xF13, 1, 0), TrapCause::IllegalInst);

  // mcycle writes are followed by the instruction's own cycle increment. A
  // low-half write of UINT32_MAX therefore carries into mcycleh immediately.
  DirectMem counter_mem;
  Hart counter(0);
  counter.reset(0);
  counter.set_x(1, 0u);
  counter.set_x(2, 0xFFFFFFFFu);
  counter.set_x(3, 7u);
  put(counter_mem, 0, csr(1, 0xB80, 1, 0));
  put(counter_mem, 4, csr(1, 0xB00, 2, 12));
  put(counter_mem, 8, csr(2, 0xB80, 0, 13));
  put(counter_mem, 12, csr(1, 0xB80, 3, 14));
  counter.step(counter_mem);
  counter.step(counter_mem);
  assert(counter.x(12) == 1u);
  assert(counter.mcycle() == 0x0000000100000000ull);
  counter.step(counter_mem);
  assert(counter.x(13) == 1u);
  counter.step(counter_mem);
  assert(counter.x(14) == 1u);
  assert(counter.mcycle() == 0x0000000700000002ull);
}

void observation_and_bounds_tests() {
  DirectMem mem;
  Hart h(0);
  h.reset(0);
  h.set_x(1, mcore::kDdrBase + 1u);
  h.set_x(2, 0xAABBCCDDu);
  put(mem, 0, s(0, 2, 1, 0));
  const auto sr = h.step(mem);
  assert(sr.retired);
  const mcore::StepObservation &obs = h.last_observation();
  assert(obs.pc == 0 && obs.inst == s(0, 2, 1, 0) && obs.retired);
  assert(!obs.rd_wen && obs.has_mem_op && obs.mem_op.is_store);
  assert(obs.mem_op.addr == mcore::kDdrBase);
  assert(obs.mem_op.wdata == 0x0000DD00u && obs.mem_op.wstrb == 0x2u);

  uint32_t value = 0;
  std::vector<uint8_t> bytes;
  assert(!mem.peek32(0x00010000u, &value));
  assert(!mem.poke32(0x00010000u, 0));
  assert(!mem.read_bytes(0x00010000u, 0x00010001u, &bytes));
  assert(!mem.set_halt_addr(0x00010000u, true));
}

void interrupt_device_tests() {
  const uint32_t msip = mcore::kPeriphBase + 0x300;
  const uint32_t mtime = mcore::kPeriphBase + 0x280;
  const uint32_t mtimecmp = mcore::kPeriphBase + 0x200;
  for (unsigned cores : {1u, 4u}) {
    DirectMem mem(nullptr, cores);
    // On the one-core bus these accesses succeed, read zero and never interrupt.
    assert(mem.levels(0) == 0);
    put(mem, msip, 1);
    assert(peek(mem, msip) == (cores == 1 ? 0u : 1u));
    assert(mem.levels(0) == (cores == 1 ? 0u : 1u << 3));
    put(mem, msip, 0);
    assert(peek(mem, msip) == 0);
    assert(mem.levels(0) == 0);

    assert(peek(mem, mtimecmp) == (cores == 1 ? 0u : UINT32_MAX));
    put(mem, mtimecmp, 6);
    put(mem, mtimecmp + 4, 1);
    put(mem, mtime + 4, 1);
    put(mem, mtime, 5);
    mem.tick_devices();  // Writing mtime replaces this tick.
    assert(peek(mem, mtimecmp) == (cores == 1 ? 0u : 6u));
    assert(peek(mem, mtimecmp + 4) == (cores == 1 ? 0u : 1u));
    assert(peek(mem, mtime) == (cores == 1 ? 0u : 5u));
    assert(peek(mem, mtime + 4) == (cores == 1 ? 0u : 1u));
    assert(mem.levels(0) == 0);
    mem.tick_devices();
    assert(peek(mem, mtime) == (cores == 1 ? 0u : 6u));
    assert(mem.levels(0) == (cores == 1 ? 0u : 1u << 7));
  }
}

void uart_semantics_tests() {
  for (unsigned cores : {1u, 4u}) {
    DirectMem dev(nullptr, cores);
    const auto word = mcore::MemSize::Word;
    assert(dev.store(0, mcore::kPeriphBase + 8, word, ~0u).ok);
    assert(dev.store(0, mcore::kPeriphBase + 12, word, ~0u).ok);
    auto ie = dev.load(0, mcore::kPeriphBase + 8, word);
    auto ip = dev.load(0, mcore::kPeriphBase + 12, word);
    assert(ie.ok && ie.value == (cores == 1 ? 0u : 3u));
    assert(ip.ok && ip.value == (cores == 1 ? 0u : 2u));
    assert(bool(dev.levels(0) & (1u << 11)) == (cores == 4));
  }

  std::ostringstream uart;
  DirectMem mem(&uart);
  const auto status = mem.load(0, mcore::kPeriphUartStatus, mcore::MemSize::Word);
  assert(status.ok && status.value == 0x6u);

  assert(mem.store(0, mcore::kPeriphUartTx, mcore::MemSize::Byte, 'B').ok);
  assert(mem.store(0, mcore::kPeriphUartTx, mcore::MemSize::Half, 0x1248u).ok);
  assert(mem.store(0, mcore::kPeriphUartTx, mcore::MemSize::Word, 0x12345657u).ok);
  // Check UART writes on byte lanes 1, 2 and 3 and on the upper halfword.
  // Each sends the low byte of the stored value.
  Hart h(0);
  h.reset(0);
  h.set_x(1, mcore::kPeriphUartTx);
  put(mem, 0, s(1, 2, 1, 0));
  put(mem, 4, s(2, 2, 1, 0));
  put(mem, 8, s(3, 2, 1, 0));
  put(mem, 12, s(2, 2, 1, 1));
  const uint32_t values[] = {'1', '2', '3', 0xAB34u};
  const uint8_t strobes[] = {0x2u, 0x4u, 0x8u, 0xCu};
  for (unsigned index = 0; index < 4; ++index) {
    h.set_x(2, values[index]);
    const auto sr = h.step(mem);
    assert(sr.retired);
    assert(h.last_observation().mem_op.wstrb == strobes[index]);
    assert(uart.str().size() == 4u + index);
    assert(uart.str().back() == static_cast<char>(values[index] & 0xFFu));
  }
  assert(uart.str() == "BHW1234");
}

void model_config_and_sim_exit_tests() {
  static_assert(mcore::kDefaultNumHarts <= mcore::kMaxHarts);
  for (uint32_t invalid_count : {0u, mcore::kMaxHarts + 1u}) {
    bool rejected = false;
    try {
      DirectMem invalid_mem(nullptr, invalid_count);
      (void)invalid_mem;
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    assert(rejected);
  }
  DirectMem default_mem;
  DirectMem one_hart_mem(nullptr, 1u);
  const auto default_num =
      default_mem.load(0, mcore::kPeriphNumCores, mcore::MemSize::Word);
  const auto one_num =
      one_hart_mem.load(0, mcore::kPeriphNumCores, mcore::MemSize::Word);
  assert(default_num.ok && default_num.value == mcore::kDefaultNumHarts);
  assert(one_num.ok && one_num.value == 1u && one_hart_mem.num_harts() == 1u);
  assert(one_hart_mem.lr(0, mcore::kDdrBase).ok);
  const auto out_of_config_lr = one_hart_mem.lr(1, mcore::kDdrBase);
  assert(!out_of_config_lr.ok &&
         out_of_config_lr.cause == mcore::TrapCause::LoadAccessFault);

  const uint32_t led = mcore::kPeriphLed;
  assert(default_mem.load(0, led, mcore::MemSize::Word).value == 0);
  assert(default_mem.store(0, led, mcore::MemSize::Word, 9).ok);
  assert(default_mem.load(0, led, mcore::MemSize::Word).value == 9);
  assert(default_mem.store(0, led, mcore::MemSize::Byte, 0xf5).ok);
  assert(default_mem.store(0, led + 1, mcore::MemSize::Byte, 0xff).ok);
  assert(default_mem.store(0, led + 2, mcore::MemSize::Half, 0xffff).ok);
  assert(default_mem.load(0, led, mcore::MemSize::Half).value == 5);
  assert(default_mem.load(0, led + 1, mcore::MemSize::Byte).value == 0);

  DirectMem byte_exit;
  assert(byte_exit.store(0, mcore::kPeriphSimExit + 1u,
                         mcore::MemSize::Byte, 0xAAu).ok);
  assert(byte_exit.sim_exit_requested());
  assert(byte_exit.sim_exit_value() == 0x0000AA00u);

  DirectMem half_exit;
  assert(half_exit.store(0, mcore::kPeriphSimExit + 2u,
                         mcore::MemSize::Half, 0xBEEFu).ok);
  assert(half_exit.sim_exit_requested());
  assert(half_exit.sim_exit_value() == 0xBEEF0000u);

  DirectMem merged_exit;
  assert(merged_exit.store(0, mcore::kPeriphSimExit, mcore::MemSize::Word,
                           0x11223344u).ok);
  assert(merged_exit.store(0, mcore::kPeriphSimExit + 1u,
                           mcore::MemSize::Byte, 0xAAu).ok);
  assert(merged_exit.sim_exit_value() == 0x1122AA44u);
  assert(merged_exit.store(0, mcore::kPeriphSimExit + 2u,
                           mcore::MemSize::Half, 0xBEEFu).ok);
  assert(merged_exit.sim_exit_value() == 0xBEEFAA44u);
  const auto exit_word =
      merged_exit.load(0, mcore::kPeriphSimExit + 3u, mcore::MemSize::Byte);
  assert(exit_word.ok && exit_word.value == 0xBEu);
}

void peripheral_bounds_test() {
  DirectMem mem;
  const auto unspecified = mem.load(0, mcore::kPeriphBase + 0x80u,
                                    mcore::MemSize::Word);
  const auto last_word = mem.load(0, mcore::kPeriphBase + mcore::kPeriphSize - 4u,
                                  mcore::MemSize::Word);
  assert(unspecified.ok && unspecified.value == 0u);
  assert(last_word.ok && last_word.value == 0u);
  assert(!mem.load(0, mcore::kPeriphBase - 1u, mcore::MemSize::Byte).ok);
  assert(!mem.load(0, mcore::kPeriphBase + mcore::kPeriphSize,
                   mcore::MemSize::Byte).ok);
}

void elf_verbatim_test(const std::string &path) {
  DirectMem mem;
  mcore::ElfImage image;
  std::string error;
  assert(mcore::load_elf32(path, &mem, &image, &error));
  std::vector<uint8_t> bytes;
  assert(mem.read_bytes(image.entry, image.entry + 2u, &bytes));
  assert(bytes.size() == 2u && bytes[0] == 0x01u && bytes[1] == 0x00u);
  Hart h(0);
  h.reset(image.entry);
  const auto sr = h.step(mem);
  assert(sr.trapped && sr.cause == TrapCause::IllegalInst);
  const auto &obs = h.last_observation();
  assert(obs.pc == image.entry && obs.inst == 0x00000001u && !obs.retired);
}

}  // namespace

int main(int argc, char **argv) {
  assert(argc == 2);
  arithmetic_branch_tests();
  trap_tests();
  fence_system_tests();
  m_edge_tests();
  amo_lrsc_tests();
  csr_counter_tests();
  interrupt_tests();
  csr_corner_tests();
  observation_and_bounds_tests();
  interrupt_device_tests();
  uart_semantics_tests();
  model_config_and_sim_exit_tests();
  peripheral_bounds_test();
  elf_verbatim_test(argv[1]);
  std::cout << "model smoke passed\n";
  return 0;
}
