// Architectural constants, address ranges and integer operations shared by the model.
#ifndef MCORE_MODEL_COMMON_H
#define MCORE_MODEL_COMMON_H

#include <cstdint>
#include <string>

namespace mcore {

constexpr uint32_t kBootBase = 0x00000000u;
constexpr uint32_t kBootSize = 16u * 1024u;
constexpr uint32_t kDdrBase = 0x40000000u;
constexpr uint32_t kDdrSize = 256u * 1024u * 1024u;
constexpr uint32_t kPeriphBase = 0xF0000000u;
constexpr uint32_t kMaxHarts = 4u;
constexpr uint32_t kDefaultNumHarts = 1u;
static_assert(kDefaultNumHarts <= kMaxHarts);
constexpr uint32_t kPeriphSize = 4u * 1024u;
constexpr uint32_t kPeriphUartTx = kPeriphBase + 0x000u;
constexpr uint32_t kPeriphUartStatus = kPeriphBase + 0x004u;
constexpr uint32_t kPeriphCtrlBase = kPeriphBase + 0x100u;
constexpr uint32_t kPeriphVersion = kPeriphCtrlBase + 0x000u;
constexpr uint32_t kPeriphNumCores = kPeriphCtrlBase + 0x004u;
constexpr uint32_t kPeriphSimExit = kPeriphCtrlBase + 0x008u;
constexpr uint32_t kPeriphLed = kPeriphCtrlBase + 0x080u;
constexpr uint32_t kPeriphCalibStatus = kPeriphCtrlBase + 0x084u;
constexpr uint32_t kBuildVersion = 4;

enum class TrapCause : uint32_t {
  InstAddrMisaligned = 0,
  InstAccessFault = 1,
  IllegalInst = 2,
  Breakpoint = 3,
  LoadAddrMisaligned = 4,
  LoadAccessFault = 5,
  StoreAddrMisaligned = 6,
  StoreAccessFault = 7,
  EcallM = 11,
};

enum class MemSize : unsigned { Byte = 1, Half = 2, Word = 4 };

enum class AmoOp {
  Swap,
  Add,
  Xor,
  And,
  Or,
  Min,
  Max,
  Minu,
  Maxu,
};

struct MemResult {
  bool ok = false;
  uint32_t value = 0;
  TrapCause cause = TrapCause::InstAccessFault;
};

struct StoreResult {
  bool ok = false;
  TrapCause cause = TrapCause::StoreAccessFault;
};

inline uint32_t line_addr(uint32_t addr) { return addr >> 4; }

inline uint32_t sign_extend(uint32_t value, unsigned bits) {
  const uint32_t mask = 1u << (bits - 1u);
  return (value ^ mask) - mask;
}

inline int32_t as_i32(uint32_t x) {
  return static_cast<int32_t>(x);
}

inline uint32_t add_u32(uint32_t a, uint32_t b) {
  return static_cast<uint32_t>(a + b);
}

inline bool in_range(uint32_t addr, uint32_t base, uint32_t size, uint32_t bytes) {
  const uint64_t a = addr;
  const uint64_t b = base;
  return a >= b && (a + bytes) <= (b + size);
}

inline bool periph_data_access_valid(uint32_t addr, uint32_t bytes) {
  return in_range(addr, kPeriphBase, kPeriphSize, bytes);
}

inline std::string hex32(uint32_t x) {
  static const char *digits = "0123456789abcdef";
  std::string out(8, '0');
  for (int i = 7; i >= 0; --i) {
    out[static_cast<size_t>(i)] = digits[x & 0xFu];
    x >>= 4;
  }
  return out;
}

}  // namespace mcore

#endif
