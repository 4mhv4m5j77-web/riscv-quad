// Load RV32 ELF segments and symbols into model memory.
#include "elf.h"

#include <fstream>

namespace mcore {

namespace {
uint16_t le16(const std::vector<uint8_t> &d, size_t o) {
  return static_cast<uint16_t>(d[o] | (static_cast<uint16_t>(d[o + 1u]) << 8));
}
uint32_t le32(const std::vector<uint8_t> &d, size_t o) {
  return static_cast<uint32_t>(d[o]) | (static_cast<uint32_t>(d[o + 1u]) << 8) |
         (static_cast<uint32_t>(d[o + 2u]) << 16) | (static_cast<uint32_t>(d[o + 3u]) << 24);
}
bool bounds(size_t size, size_t off, size_t len) { return off <= size && len <= size - off; }

}  // namespace

bool load_elf32(const std::string &path, DirectMem *mem, ElfImage *image, std::string *error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    *error = "cannot open ELF";
    return false;
  }
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (d.size() < 52u || d[0] != 0x7Fu || d[1] != 'E' || d[2] != 'L' || d[3] != 'F' ||
      d[4] != 1 || d[5] != 1 || le16(d, 16) != 2 || le16(d, 18) != 243) {
    *error = "not a 32-bit little-endian RISC-V ET_EXEC ELF";
    return false;
  }
  image->entry = le32(d, 24);
  const uint32_t phoff = le32(d, 28);
  const uint32_t shoff = le32(d, 32);
  const uint16_t phentsize = le16(d, 42);
  const uint16_t phnum = le16(d, 44);
  const uint16_t shentsize = le16(d, 46);
  const uint16_t shnum = le16(d, 48);

  for (uint16_t i = 0; i < phnum; ++i) {
    const size_t off = static_cast<size_t>(phoff) + static_cast<size_t>(i) * phentsize;
    if (!bounds(d.size(), off, 32u)) {
      *error = "program header out of range";
      return false;
    }
    if (le32(d, off) != 1u) {
      continue;
    }
    const uint32_t p_offset = le32(d, off + 4u);
    const uint32_t p_paddr = le32(d, off + 12u);
    const uint32_t p_filesz = le32(d, off + 16u);
    const uint32_t p_memsz = le32(d, off + 20u);
    if (!bounds(d.size(), p_offset, p_filesz) || p_filesz > p_memsz) {
      *error = "bad PT_LOAD bounds";
      return false;
    }
    std::vector<uint8_t> bytes(p_memsz, 0);
    for (uint32_t j = 0; j < p_filesz; ++j) {
      bytes[j] = d[p_offset + j];
    }
    if (!mem->write_image(p_paddr, bytes, error)) {
      return false;
    }
  }

  for (uint16_t i = 0; i < shnum; ++i) {
    const size_t off = static_cast<size_t>(shoff) + static_cast<size_t>(i) * shentsize;
    if (!bounds(d.size(), off, 40u)) {
      continue;
    }
    const uint32_t sh_type = le32(d, off + 4u);
    if (sh_type != 2u) {
      continue;
    }
    const uint32_t sym_off = le32(d, off + 16u);
    const uint32_t sym_size = le32(d, off + 20u);
    const uint32_t sym_link = le32(d, off + 24u);
    const uint32_t sym_entsize = le32(d, off + 36u);
    if (sym_entsize == 0 || sym_link >= shnum || !bounds(d.size(), sym_off, sym_size)) {
      continue;
    }
    const size_t str_hdr = static_cast<size_t>(shoff) + static_cast<size_t>(sym_link) * shentsize;
    if (!bounds(d.size(), str_hdr, 40u)) {
      continue;
    }
    const uint32_t str_off = le32(d, str_hdr + 16u);
    const uint32_t str_size = le32(d, str_hdr + 20u);
    if (!bounds(d.size(), str_off, str_size)) {
      continue;
    }
    for (uint32_t so = 0; so + 16u <= sym_size; so += sym_entsize) {
      const size_t sym = sym_off + so;
      const uint32_t name = le32(d, sym);
      const uint32_t value = le32(d, sym + 4u);
      if (name >= str_size) {
        continue;
      }
      std::string s;
      for (uint32_t p = str_off + name; p < str_off + str_size && d[p] != 0; ++p) {
        s.push_back(static_cast<char>(d[p]));
      }
      if (!s.empty()) {
        image->symbols[s] = value;
      }
    }
  }
  return true;
}

}  // namespace mcore
