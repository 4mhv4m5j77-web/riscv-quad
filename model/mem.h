// Memory interfaces and backing storage for the reference model.
#ifndef MCORE_MODEL_MEM_H
#define MCORE_MODEL_MEM_H

#include <array>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

#include "common.h"
#include "interrupt_devices.h"

namespace mcore {

struct Reservation {
  bool valid = false;
  uint32_t line = 0;
};

class MemPort {
 public:
  virtual ~MemPort() = default;
  virtual void retire(unsigned hart) {}
  virtual MemResult fetch32(uint32_t addr) = 0;
  virtual MemResult load(unsigned hart, uint32_t addr, MemSize size) = 0;
  virtual StoreResult store(unsigned hart, uint32_t addr, MemSize size, uint32_t value) = 0;
  virtual MemResult lr(unsigned hart, uint32_t addr) = 0;
  virtual StoreResult check_sc_addr(uint32_t addr) = 0;
  virtual MemResult sc(unsigned hart, uint32_t addr, uint32_t value) = 0;
  virtual MemResult amo(unsigned hart, uint32_t addr, AmoOp op, uint32_t value) = 0;
};

class DirectMem : public MemPort {
 public:
  explicit DirectMem(std::ostream *uart = nullptr,
                     uint32_t num_harts = kDefaultNumHarts, bool uart_present = true);

  void retire(unsigned hart) override;
  unsigned levels(unsigned hart) const {
    if (!has_interrupts()) return 0;
    return devices_.levels(hart) | (unsigned(uart_present_ && (uart_ie_ & 2)) << 11);
  }
  void tick_devices() {
    if (has_interrupts() && !wrote_time_) devices_.tick();
    wrote_time_ = false;
  }
  MemResult fetch32(uint32_t addr) override;
  MemResult load(unsigned hart, uint32_t addr, MemSize size) override;
  StoreResult store(unsigned hart, uint32_t addr, MemSize size, uint32_t value) override;
  MemResult lr(unsigned hart, uint32_t addr) override;
  StoreResult check_sc_addr(uint32_t addr) override;
  MemResult sc(unsigned hart, uint32_t addr, uint32_t value) override;
  MemResult amo(unsigned hart, uint32_t addr, AmoOp op, uint32_t value) override;

  bool mapped(uint32_t addr, uint32_t bytes) const;
  bool write_image(uint32_t addr, const std::vector<uint8_t> &bytes, std::string *error);
  bool peek32(uint32_t addr, uint32_t *value) const;
  bool poke32(uint32_t addr, uint32_t value);
  bool read_bytes(uint32_t begin, uint32_t end, std::vector<uint8_t> *bytes) const;

  const std::vector<uint8_t> &boot_bytes() const { return boot_; }
  const std::vector<uint8_t> &ddr_bytes() const { return ddr_; }
  bool sim_exit_requested() const { return sim_exit_requested_; }
  uint32_t sim_exit_value() const { return sim_exit_value_; }
  uint32_t num_harts() const { return num_harts_; }
  bool set_halt_addr(uint32_t addr, bool enabled) {
    if (enabled && !mapped(addr, 4u)) {
      return false;
    }
    halt_addr_ = addr;
    halt_addr_enabled_ = enabled;
    return true;
  }
  bool halt_store_seen() const { return halt_store_seen_; }
  uint32_t halt_store_value() const { return halt_store_value_; }

 private:
  enum class Region { Boot, Ddr, Periph, Invalid };
  Region region(uint32_t addr, uint32_t bytes) const;
  bool read_u8(uint32_t addr, uint8_t *value) const;
  bool write_u8(uint32_t addr, uint8_t value);
  bool read_word_raw(uint32_t addr, uint32_t *value) const;
  bool write_word_raw(uint32_t addr, uint32_t value);
  void invalidate_others(unsigned hart, uint32_t line);
  void clear_issuer(unsigned hart);
  // soc_single has no timer, software requests or UART interrupt registers.
  bool has_interrupts() const { return num_harts_ > 1; }
  MemResult periph_load(uint32_t addr, MemSize size) const;
  StoreResult periph_store(uint32_t addr, MemSize size, uint32_t value);

  uint32_t num_harts_;
  std::vector<uint8_t> boot_;
  std::vector<uint8_t> ddr_;
  std::array<Reservation, kMaxHarts> bank_res_{};
  std::ostream *uart_;
  bool uart_present_;
  std::array<uint32_t, kMaxHarts> commits_{};
  InterruptDevices devices_;
  bool wrote_time_ = false;
  unsigned uart_ie_ = 0;
  uint8_t led_ = 0;
  bool sim_exit_requested_ = false;
  uint32_t sim_exit_value_ = 0;
  bool halt_addr_enabled_ = false;
  uint32_t halt_addr_ = 0;
  bool halt_store_seen_ = false;
  uint32_t halt_store_value_ = 0;
};

}  // namespace mcore

#endif
