// Compare all valid D-cache lines and every backing RAM line that must be current.
#pragma once
#include <array>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include <vector>
#include "mem.h"

class FinalMemory {
 public:
  FinalMemory(const mcore::DirectMem &mem, size_t boot_lines, size_t ddr_lines)
      : mem_(mem), boot_(boot_lines), ddr_(ddr_lines) {}

  template<class Tags, class Bits, class Lane>
  void way(unsigned bank, unsigned banks, const Tags &tags, const Bits &valid, const Bits &dirty,
           const std::array<Lane *, 4> &lanes) {
    const unsigned sets = std::size(tags.m_storage);
    for (unsigned set = 0; set < sets; ++set) {
      if (!bit(valid, set)) continue;
      const uint32_t addr = ((tags[set] * sets + set) * banks + bank) * 16;
      auto &region = addr < mcore::kDdrBase ? boot_ : ddr_;
      const unsigned line = (addr < mcore::kDdrBase ? addr : addr - mcore::kDdrBase) / 16;
      if (line >= region.size())
        throw std::runtime_error("D-cache tag outside RAM at " + mcore::hex32(addr));
      if (region[line]) throw std::runtime_error("duplicate D-cache tag at " + mcore::hex32(addr));
      region[line] = bit(dirty, set) ? Dirty : Clean;
      for (unsigned i = 0; i < 4; ++i) word("D-cache", addr + 4*i, (*lanes[i])[set]);
    }
  }

  template<class Boot, class Ddr>
  void backing(const Boot &boot, const Ddr &ddr) const {
    ram(boot, mcore::kBootBase, boot_);
    ram(ddr, mcore::kDdrBase, ddr_);
  }

 private:
  enum Line : uint8_t { Absent, Clean, Dirty };
  const mcore::DirectMem &mem_;
  std::vector<Line> boot_, ddr_;

  template<class Bits> static bool bit(const Bits &bits, unsigned set) {
    if constexpr (std::is_integral_v<Bits>) return (bits >> set) & 1u;
    else return (bits[set / 32] >> (set % 32)) & 1u;
  }

  void word(const char *source, uint32_t addr, uint32_t actual) const {
    uint32_t expected;
    if (!mem_.peek32(addr, &expected) || actual != expected)
      throw std::runtime_error(std::string(source) + " mismatch at " + mcore::hex32(addr));
  }

  template<class Ram>
  void ram(const Ram &data, uint32_t base, const std::vector<Line> &lines) const {
    for (unsigned i = 0; i < lines.size(); ++i) {
      if (lines[i] == Dirty) continue;
      for (unsigned w = 0; w < 4; ++w) word("backing RAM", base + 16*i + 4*w, data[i][w]);
    }
  }
};

// Verilator flattens each generated bank, way and word lane into a separate member.
#define FINAL_LANE(WAY,B,W,L) &WAY(B,W,g_lane__BRA__##L##__KET____DOT__u_data__DOT__mem)
#define FINAL_WAY(WAY,B,W,N) \
  check.way(B, N, WAY(B,W,u_tag__DOT__mem), WAY(B,W,valid_w), WAY(B,W,dirty_w), \
            std::array{FINAL_LANE(WAY,B,W,0), FINAL_LANE(WAY,B,W,1), \
                       FINAL_LANE(WAY,B,W,2), FINAL_LANE(WAY,B,W,3)})

template<class Root, class Ddr>
void compare_single_memory(const Root *r, const Ddr &ddr, const mcore::DirectMem &mem) {
  const auto &boot = r->soc_single__DOT__u_bootram__DOT__mem;
  FinalMemory check(mem, std::size(boot.m_storage), std::size(ddr.m_storage));
#define WAY(B,W,F) r->soc_single__DOT__u_dcache__DOT__g_way__BRA__##W##__KET____DOT__##F
  FINAL_WAY(WAY,0,0,1);
  FINAL_WAY(WAY,0,1,1);
#undef WAY
  check.backing(boot, ddr);
}

template<class Root, class Ddr>
void compare_quad_memory(const Root *r, const Ddr &ddr, const mcore::DirectMem &mem) {
  const auto &boot = r->soc_mcore__DOT__u_bootram__DOT__mem;
  FinalMemory check(mem, std::size(boot.m_storage), std::size(ddr.m_storage));
#define WAY(B,W,F) \
  r->soc_mcore__DOT__g_dbank__BRA__##B##__KET____DOT__u_dbank__DOT__g_way__BRA__##W##__KET____DOT__##F
#define BANK(B) FINAL_WAY(WAY,B,0,4); FINAL_WAY(WAY,B,1,4)
  BANK(0); BANK(1); BANK(2); BANK(3);
#undef BANK
#undef WAY
  check.backing(boot, ddr);
}
#undef FINAL_WAY
#undef FINAL_LANE
