// Software requests and timer registers on the four-core peripheral bus.
#pragma once
#include <array>
#include <cstdint>

namespace mcore {
class InterruptDevices {
 public:
  static bool mapped(unsigned addr) { return addr >= 0x200 && addr < 0x400; }

  unsigned levels(unsigned hart) const {
    return (soft_[hart] << 3) | (unsigned(time_ >= alarm_[hart]) << 7);
  }

  uint32_t read(unsigned addr) const {
    unsigned word = addr / 4;
    if (word >= 0xc0 && word < 0xc4) return soft_[word - 0xc0];
    if (word >= 0x80 && word < 0x88) return alarm_[(word - 0x80) / 2] >> (32 * (word % 2));
    if (word == 0xa0 || word == 0xa1) return time_ >> (32 * (word % 2));
    return 0;
  }

  // One clock, including a possible accepted write. A write to time replaces that tick.
  void tick(unsigned addr = 0, uint32_t data = 0, unsigned lanes = 0) {
    if (!write(addr, data, lanes)) ++time_;
  }

  bool write(unsigned addr, uint32_t data, unsigned lanes) {
    unsigned word = addr / 4;
    if (lanes && (word == 0xa0 || word == 0xa1)) {
      merge(time_, word, data, lanes);
      return true;
    }
    if (lanes && word >= 0x80 && word < 0x88) merge(alarm_[(word - 0x80) / 2], word, data, lanes);
    if ((lanes & 1) && word >= 0xc0 && word < 0xc4) soft_[word - 0xc0] = data & 1;
    return false;
  }

 private:
  static void merge(uint64_t &reg, unsigned word, uint32_t data, unsigned lanes) {
    uint64_t mask = 0;
    for (unsigned i = 0; i < 4; ++i)
      if (lanes & (1 << i)) mask |= uint64_t(255) << (8 * i);
    unsigned shift = 32 * (word % 2);
    reg = (reg & ~(mask << shift)) | ((data & mask) << shift);
  }

  std::array<unsigned, 4> soft_{};
  std::array<uint64_t, 4> alarm_{UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX};
  uint64_t time_ = 0;
};
}
