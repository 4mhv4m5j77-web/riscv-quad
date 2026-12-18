// Boot RAM, DDR, devices and shared atomic reservations.
#include "mem.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace mcore {
namespace {

uint32_t checked_num_harts(uint32_t num_harts) {
  if (num_harts == 0u || num_harts > kMaxHarts) {
    throw std::invalid_argument("num_harts outside supported range");
  }
  return num_harts;
}

}  // namespace

DirectMem::DirectMem(std::ostream *uart, uint32_t num_harts, bool uart_present)
    : num_harts_(checked_num_harts(num_harts)),
      boot_(kBootSize, 0),
      ddr_(kDdrSize, 0),
      uart_(uart), uart_present_(uart_present) {}

DirectMem::Region DirectMem::region(uint32_t addr, uint32_t bytes) const {
  if (in_range(addr, kBootBase, kBootSize, bytes)) {
    return Region::Boot;
  }
  if (in_range(addr, kDdrBase, kDdrSize, bytes)) {
    return Region::Ddr;
  }
  if (periph_data_access_valid(addr, bytes)) {
    return Region::Periph;
  }
  return Region::Invalid;
}

bool DirectMem::mapped(uint32_t addr, uint32_t bytes) const {
  return region(addr, bytes) != Region::Invalid;
}

bool DirectMem::read_u8(uint32_t addr, uint8_t *value) const {
  if (in_range(addr, kBootBase, kBootSize, 1)) {
    *value = boot_[addr - kBootBase];
    return true;
  }
  if (in_range(addr, kDdrBase, kDdrSize, 1)) {
    *value = ddr_[addr - kDdrBase];
    return true;
  }
  return false;
}

bool DirectMem::write_u8(uint32_t addr, uint8_t value) {
  if (in_range(addr, kBootBase, kBootSize, 1)) {
    boot_[addr - kBootBase] = value;
    return true;
  }
  if (in_range(addr, kDdrBase, kDdrSize, 1)) {
    ddr_[addr - kDdrBase] = value;
    return true;
  }
  return false;
}

bool DirectMem::read_word_raw(uint32_t addr, uint32_t *value) const {
  uint8_t bytes[4] = {};
  for (uint32_t i = 0; i < 4u; ++i) {
    if (!read_u8(addr + i, &bytes[i])) {
      return false;
    }
  }
  *value = static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) |
           (static_cast<uint32_t>(bytes[3]) << 24);
  return true;
}

bool DirectMem::write_word_raw(uint32_t addr, uint32_t value) {
  if (region(addr, 4u) != Region::Boot && region(addr, 4u) != Region::Ddr) {
    return false;
  }
  for (uint32_t i = 0; i < 4u; ++i) {
    if (!write_u8(addr + i, static_cast<uint8_t>(value >> (8u * i)))) {
      return false;
    }
  }
  return true;
}

MemResult DirectMem::fetch32(uint32_t addr) {
  if ((addr & 0x3u) != 0 || region(addr, 4) == Region::Periph || region(addr, 4) == Region::Invalid) {
    return {false, 0, TrapCause::InstAccessFault};
  }
  uint32_t value = 0;
  if (!read_word_raw(addr, &value)) {
    return {false, 0, TrapCause::InstAccessFault};
  }
  return {true, value, TrapCause::InstAccessFault};
}

void DirectMem::retire(unsigned hart) {
  if (hart < num_harts_) ++commits_[hart];
}

MemResult DirectMem::periph_load(uint32_t addr, MemSize size) const {
  uint32_t word = 0;
  const uint32_t word_addr = addr & ~0x3u;
  if (has_interrupts() && devices_.mapped(addr - kPeriphBase)) {
    word = devices_.read(addr - kPeriphBase);
  } else if (uart_present_ && has_interrupts() && word_addr == kPeriphBase + 8) {
    word = uart_ie_;
  } else if (uart_present_ && has_interrupts() && word_addr == kPeriphBase + 12) {
    word = 2;  // The instruction model delivers each output byte immediately.
  } else if (uart_present_ && word_addr == kPeriphUartStatus) {
    word = 0x6u;
  } else if (word_addr == kPeriphVersion) {
    word = kBuildVersion;
  } else if (word_addr == kPeriphNumCores) {
    word = num_harts_;
  } else if (word_addr >= kPeriphCtrlBase + 0x10 && word_addr < kPeriphCtrlBase + 0x20) {
    word = commits_[(word_addr - kPeriphCtrlBase - 0x10) / 4];
  } else if (word_addr == kPeriphLed) {
    word = led_;
  } else if (word_addr == kPeriphSimExit) {
    word = sim_exit_value_;
  }
  const unsigned shift = (addr & 0x3u) * 8u;
  if (size == MemSize::Byte) {
    word = (word >> shift) & 0xFFu;
  } else if (size == MemSize::Half) {
    word = (word >> shift) & 0xFFFFu;
  }
  return {true, word, TrapCause::LoadAccessFault};
}

StoreResult DirectMem::periph_store(uint32_t addr, MemSize size, uint32_t value) {
  // Every byte lane carries the low byte of a subword store. UART DATA sends that byte.
  if ((addr & ~0x3u) == kPeriphUartTx && uart_present_ && uart_ != nullptr) {
    *uart_ << static_cast<char>(value & 0xFFu);
    uart_->flush();
  }
  if (has_interrupts() && devices_.mapped(addr - kPeriphBase)) {
    unsigned lane = addr % 4;
    unsigned lanes = ((1u << unsigned(size)) - 1) << lane;
    wrote_time_ |= devices_.write(addr - kPeriphBase, value << (8 * lane), lanes);
  }
  if (uart_present_ && has_interrupts() && addr == kPeriphBase + 8) uart_ie_ = value & 3;
  if (addr == kPeriphLed) led_ = value & 0xfu;  // Only byte lane zero drives the LEDs.
  if ((addr & ~0x3u) == kPeriphSimExit) {
    const uint32_t byte_offset = addr & 0x3u;
    const uint32_t byte_count = static_cast<uint32_t>(size);
    const uint32_t lane_bits = byte_count * 8u;
    const uint32_t unshifted_mask =
        lane_bits == 32u ? 0xFFFFFFFFu : ((1u << lane_bits) - 1u);
    const uint32_t lane_mask = unshifted_mask << (byte_offset * 8u);
    const uint32_t bus_wdata = value << (byte_offset * 8u);
    sim_exit_requested_ = true;
    sim_exit_value_ = (sim_exit_value_ & ~lane_mask) | (bus_wdata & lane_mask);
  }
  return {true, TrapCause::StoreAccessFault};
}

MemResult DirectMem::load(unsigned, uint32_t addr, MemSize size) {
  const uint32_t bytes = static_cast<uint32_t>(size);
  if ((addr & (bytes - 1u)) != 0) {
    return {false, 0, TrapCause::LoadAddrMisaligned};
  }
  const Region r = region(addr, bytes);
  if (r == Region::Invalid) {
    return {false, 0, TrapCause::LoadAccessFault};
  }
  if (r == Region::Periph) {
    return periph_load(addr, size);
  }
  uint32_t value = 0;
  for (uint32_t i = 0; i < bytes; ++i) {
    uint8_t byte = 0;
    if (!read_u8(addr + i, &byte)) {
      return {false, 0, TrapCause::LoadAccessFault};
    }
    value |= static_cast<uint32_t>(byte) << (8u * i);
  }
  return {true, value, TrapCause::LoadAccessFault};
}

void DirectMem::invalidate_others(unsigned hart, uint32_t line) {
  for (uint32_t i = 0; i < num_harts_; ++i) {
    if (i != hart && bank_res_[i].valid && bank_res_[i].line == line) {
      bank_res_[i].valid = false;
    }
  }
}

void DirectMem::clear_issuer(unsigned hart) {
  if (hart < num_harts_) {
    bank_res_[hart].valid = false;
  }
}

StoreResult DirectMem::store(unsigned hart, uint32_t addr, MemSize size, uint32_t value) {
  const uint32_t bytes = static_cast<uint32_t>(size);
  if ((addr & (bytes - 1u)) != 0) {
    return {false, TrapCause::StoreAddrMisaligned};
  }
  const Region r = region(addr, bytes);
  if (r == Region::Invalid) {
    return {false, TrapCause::StoreAccessFault};
  }
  if (halt_addr_enabled_ && size == MemSize::Word && addr == halt_addr_ && (value & 1u) != 0) {
    halt_store_seen_ = true;
    halt_store_value_ = value;
  }
  if (r == Region::Periph) {
    return periph_store(addr, size, value);
  }
  for (uint32_t i = 0; i < bytes; ++i) {
    if (!write_u8(addr + i, static_cast<uint8_t>(value >> (8u * i)))) {
      return {false, TrapCause::StoreAccessFault};
    }
  }
  invalidate_others(hart, line_addr(addr));
  return {true, TrapCause::StoreAccessFault};
}

MemResult DirectMem::lr(unsigned hart, uint32_t addr) {
  if ((addr & 0x3u) != 0) {
    return {false, 0, TrapCause::LoadAddrMisaligned};
  }
  const Region r = region(addr, 4);
  if (r == Region::Invalid || r == Region::Periph) {
    return {false, 0, TrapCause::LoadAccessFault};
  }
  if (hart >= num_harts_) {
    return {false, 0, TrapCause::LoadAccessFault};
  }
  bank_res_[hart] = {true, line_addr(addr)};
  uint32_t value = 0;
  if (!read_word_raw(addr, &value)) {
    return {false, 0, TrapCause::LoadAccessFault};
  }
  return {true, value, TrapCause::LoadAccessFault};
}

StoreResult DirectMem::check_sc_addr(uint32_t addr) {
  if ((addr & 0x3u) != 0) {
    return {false, TrapCause::StoreAddrMisaligned};
  }
  const Region r = region(addr, 4);
  if (r == Region::Invalid || r == Region::Periph) {
    return {false, TrapCause::StoreAccessFault};
  }
  return {true, TrapCause::StoreAccessFault};
}

MemResult DirectMem::sc(unsigned hart, uint32_t addr, uint32_t value) {
  const StoreResult check = check_sc_addr(addr);
  if (!check.ok) {
    return {false, 0, check.cause};
  }
  if (hart >= num_harts_) {
    return {false, 0, TrapCause::StoreAccessFault};
  }
  const uint32_t line = line_addr(addr);
  const bool success = bank_res_[hart].valid && bank_res_[hart].line == line;
  clear_issuer(hart);
  if (success) {
    if (!write_word_raw(addr, value)) {
      return {false, 0, TrapCause::StoreAccessFault};
    }
    invalidate_others(hart, line);
  }
  return {true, success ? 0u : 1u, TrapCause::StoreAccessFault};
}

MemResult DirectMem::amo(unsigned hart, uint32_t addr, AmoOp op, uint32_t value) {
  if ((addr & 0x3u) != 0) {
    return {false, 0, TrapCause::StoreAddrMisaligned};
  }
  const Region r = region(addr, 4);
  if (r == Region::Invalid || r == Region::Periph) {
    return {false, 0, TrapCause::StoreAccessFault};
  }
  uint32_t old = 0;
  if (!read_word_raw(addr, &old)) {
    return {false, 0, TrapCause::StoreAccessFault};
  }
  uint32_t next = old;
  switch (op) {
    case AmoOp::Swap: next = value; break;
    case AmoOp::Add: next = add_u32(old, value); break;
    case AmoOp::Xor: next = old ^ value; break;
    case AmoOp::And: next = old & value; break;
    case AmoOp::Or: next = old | value; break;
    case AmoOp::Min: next = as_i32(old) < as_i32(value) ? old : value; break;
    case AmoOp::Max: next = as_i32(old) > as_i32(value) ? old : value; break;
    case AmoOp::Minu: next = old < value ? old : value; break;
    case AmoOp::Maxu: next = old > value ? old : value; break;
  }
  if (!write_word_raw(addr, next)) {
    return {false, 0, TrapCause::StoreAccessFault};
  }
  invalidate_others(hart, line_addr(addr));
  return {true, old, TrapCause::StoreAccessFault};
}

bool DirectMem::write_image(uint32_t addr, const std::vector<uint8_t> &bytes, std::string *error) {
  const Region r = region(addr, static_cast<uint32_t>(bytes.size()));
  if (r != Region::Boot && r != Region::Ddr) {
    if (error != nullptr) {
      *error = "PT_LOAD outside mapped executable RAM";
    }
    return false;
  }
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (!write_u8(addr + static_cast<uint32_t>(i), bytes[i])) {
      if (error != nullptr) {
        *error = "PT_LOAD write outside mapped executable RAM";
      }
      return false;
    }
  }
  return true;
}

bool DirectMem::peek32(uint32_t addr, uint32_t *value) const {
  const Region r = region(addr, 4u);
  if (r == Region::Boot || r == Region::Ddr) {
    return read_word_raw(addr, value);
  }
  if (r == Region::Periph) {
    const MemResult result = periph_load(addr, MemSize::Word);
    *value = result.value;
    return result.ok;
  }
  return false;
}

bool DirectMem::poke32(uint32_t addr, uint32_t value) {
  const Region r = region(addr, 4u);
  if (r == Region::Boot || r == Region::Ddr) {
    return write_word_raw(addr, value);
  }
  if (r == Region::Periph) {
    return periph_store(addr, MemSize::Word, value).ok;
  }
  return false;
}

bool DirectMem::read_bytes(uint32_t begin, uint32_t end, std::vector<uint8_t> *bytes) const {
  bytes->clear();
  if (end < begin || !mapped(begin, end - begin)) {
    return false;
  }
  bytes->reserve(end - begin);
  for (uint32_t addr = begin; addr < end; ++addr) {
    uint8_t value = 0;
    const Region r = region(addr, 1u);
    if (r == Region::Boot || r == Region::Ddr) {
      if (!read_u8(addr, &value)) {
        return false;
      }
    } else if (r == Region::Periph) {
      value = static_cast<uint8_t>(periph_load(addr, MemSize::Byte).value);
    } else {
      return false;
    }
    bytes->push_back(value);
  }
  return true;
}

}  // namespace mcore
