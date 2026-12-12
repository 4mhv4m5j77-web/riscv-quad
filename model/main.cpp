// Run an ELF on the reference model and optionally write a signature or trace.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "elf.h"
#include "hart.h"

namespace {

bool parse_u32(const std::string &s, uint32_t *out) {
  char *end = nullptr;
  const unsigned long value = std::strtoul(s.c_str(), &end, 0);
  if (end == s.c_str() || *end != '\0' || value > std::numeric_limits<uint32_t>::max()) {
    return false;
  }
  *out = static_cast<uint32_t>(value);
  return true;
}

bool parse_u64(const std::string &s, uint64_t *out) {
  char *end = nullptr;
  const unsigned long long value = std::strtoull(s.c_str(), &end, 0);
  if (end == s.c_str() || *end != '\0') {
    return false;
  }
  *out = value;
  return true;
}

void usage(const char *program) {
  std::cerr << "usage: " << program << " --elf file [--sig file] [--sig-begin addr] [--sig-end addr]\n"
            << "                 [--halt-addr addr] [--halt-tohost] [--max-insns N] [--trace file]\n"
            << "                 [--num-harts N]\n";
}

}  // namespace

int main(int argc, char **argv) {
  std::string elf_path;
  std::string sig_path;
  std::string trace_path;
  uint32_t sig_begin = 0;
  uint32_t sig_end = 0;
  bool have_sig_begin = false;
  bool have_sig_end = false;
  bool halt_tohost = false;
  bool have_halt_addr = false;
  uint32_t halt_addr = 0;
  uint64_t max_insns = 100000000ull;
  uint32_t num_harts = mcore::kDefaultNumHarts;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto need = [&](std::string *out) -> bool {
      if (i + 1 >= argc) return false;
      *out = argv[++i];
      return true;
    };
    std::string val;
    if (arg == "--elf" && need(&elf_path)) {
    } else if (arg == "--sig" && need(&sig_path)) {
    } else if (arg == "--sig-begin" && need(&val) && parse_u32(val, &sig_begin)) {
      have_sig_begin = true;
    } else if (arg == "--sig-end" && need(&val) && parse_u32(val, &sig_end)) {
      have_sig_end = true;
    } else if (arg == "--halt-addr" && need(&val) && parse_u32(val, &halt_addr)) {
      have_halt_addr = true;
    } else if (arg == "--halt-tohost") {
      halt_tohost = true;
    } else if (arg == "--max-insns" && need(&val) && parse_u64(val, &max_insns)) {
    } else if (arg == "--trace" && need(&trace_path)) {
    } else if (arg == "--num-harts" && need(&val)) {
      if (!parse_u32(val, &num_harts) || num_harts == 0u ||
          num_harts > mcore::kMaxHarts) {
        usage(argv[0]);
        return 3;
      }
    } else {
      usage(argv[0]);
      return 3;
    }
  }
  if (elf_path.empty()) {
    usage(argv[0]);
    return 3;
  }

  mcore::DirectMem mem(&std::cout, num_harts);
  mcore::ElfImage image;
  std::string error;
  if (!mcore::load_elf32(elf_path, &mem, &image, &error)) {
    std::cerr << "ELF load error: " << error << "\n";
    return 3;
  }
  if (!have_sig_begin) {
    auto it = image.symbols.find("begin_signature");
    if (it != image.symbols.end()) {
      sig_begin = it->second;
      have_sig_begin = true;
    }
  }
  if (!have_sig_end) {
    auto it = image.symbols.find("end_signature");
    if (it != image.symbols.end()) {
      sig_end = it->second;
      have_sig_end = true;
    }
  }
  if (!have_halt_addr && halt_tohost) {
    auto it = image.symbols.find("tohost");
    if (it != image.symbols.end()) {
      halt_addr = it->second;
      have_halt_addr = true;
    } else {
      std::cerr << "--halt-tohost requested but symbol tohost not found\n";
      return 3;
    }
  }
  if (have_halt_addr) {
    if (!mem.set_halt_addr(halt_addr, true)) {
      std::cerr << "halt address outside mapped regions\n";
      return 3;
    }
  }

  std::ofstream trace_file;
  std::ostream *trace = nullptr;
  if (!trace_path.empty()) {
    trace_file.open(trace_path);
    if (!trace_file) {
      std::cerr << "cannot open trace file\n";
      return 3;
    }
    trace = &trace_file;
  }

  std::vector<mcore::Hart> harts;
  for (uint32_t id = 0; id < num_harts; ++id) harts.emplace_back(id);
  for (auto &hart : harts) hart.reset(image.entry);
  uint64_t steps = 0;
  int exit_code = 2;
  bool halted = false;
  while (!halted && steps < max_insns) {
    for (auto &hart : harts) {
      hart.step(mem, trace, mem.levels(hart.csr(0xf14)));
      mem.tick_devices();
      ++steps;
      if (mem.sim_exit_requested()) {
        exit_code = mem.sim_exit_value() == 0 ? 0 : 1;
        halted = true;
        break;
      }
      if (mem.halt_store_seen()) {
        const uint32_t value = mem.halt_store_value();
        exit_code = (value & 1u) != 0 && value == 1u ? 0 : 1;
        if (exit_code != 0) {
          std::cerr << "tohost fail value 0x" << mcore::hex32(value) << "\n";
        }
        halted = true;
        break;
      }
      if (steps >= max_insns) break;
    }
  }
  if (!halted && steps >= max_insns) {
    std::cerr << "max-insns exceeded, pc=0x"
              << mcore::hex32(harts.front().pc()) << "\n";
    exit_code = 2;
  }

  if (!sig_path.empty()) {
    if (!have_sig_begin || !have_sig_end || sig_end < sig_begin ||
        ((sig_end - sig_begin) & 0x3u) != 0 || !mem.mapped(sig_begin, sig_end - sig_begin)) {
      std::cerr << "bad or missing signature range\n";
      return 3;
    }
    std::ofstream sig(sig_path);
    if (!sig) {
      std::cerr << "cannot open signature output\n";
      return 3;
    }
    for (uint32_t addr = sig_begin; addr < sig_end; addr += 4u) {
      uint32_t value = 0;
      if (!mem.peek32(addr, &value)) {
        std::cerr << "signature address outside mapped regions\n";
        return 3;
      }
      sig << mcore::hex32(value) << "\n";
    }
  }
  return exit_code;
}
