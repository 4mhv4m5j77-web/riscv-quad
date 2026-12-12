// Extract the addressed byte, halfword or word from a device bus response.
#pragma once
#include "common.h"

inline uint32_t extract_load(uint32_t inst, uint32_t addr, uint32_t word) {
  const unsigned funct3 = (inst >> 12) & 7u;
  const unsigned shift = (addr & 3u) * 8u;
  if (funct3 == 0) return mcore::sign_extend((word >> shift) & 0xffu, 8);
  if (funct3 == 4) return (word >> shift) & 0xffu;
  if (funct3 == 1) return mcore::sign_extend((word >> shift) & 0xffffu, 16);
  if (funct3 == 5) return (word >> shift) & 0xffffu;
  return word;
}
