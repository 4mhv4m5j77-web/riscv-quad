// ELF entry address, segments and symbol lookup.
#ifndef MCORE_MODEL_ELF_H
#define MCORE_MODEL_ELF_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "mem.h"

namespace mcore {

struct ElfImage {
  uint32_t entry = 0;
  std::map<std::string, uint32_t> symbols;
};

bool load_elf32(const std::string &path, DirectMem *mem, ElfImage *image, std::string *error);

}  // namespace mcore

#endif
