// Machine CSR reads, writes and counter updates.
#include "csr.h"

namespace mcore {

namespace {
constexpr uint32_t kMstatusMie = 1u << 3;
constexpr uint32_t kMstatusMpie = 1u << 7;
constexpr uint32_t kMstatusMpp = 3u << 11;

bool is_ro(uint16_t addr) {
  return addr == 0xF11u || addr == 0xF12u || addr == 0xF13u || addr == 0xF14u;
}
}  // namespace

CsrFile::CsrFile(uint32_t hart_id) : hart_id_(hart_id) {}

bool CsrFile::can_read(uint16_t addr) const {
  switch (addr) {
    case 0x300u:
    case 0x301u:
    case 0x304u:
    case 0x305u:
    case 0x340u:
    case 0x341u:
    case 0x342u:
    case 0x343u:
    case 0x344u:
    case 0xB00u:
    case 0xB02u:
    case 0xB80u:
    case 0xB82u:
    case 0xF11u:
    case 0xF12u:
    case 0xF13u:
    case 0xF14u:
      return true;
    default:
      return false;
  }
}

bool CsrFile::can_write(uint16_t addr) const {
  if (!can_read(addr)) {
    return false;
  }
  return !is_ro(addr);
}

uint32_t CsrFile::interrupt_cause() const {
  if (!(mstatus_ & kMstatusMie)) return 0;
  for (unsigned bit : {11u, 3u, 7u})
    if ((mie_ & mip_) & (1u << bit)) return 0x80000000u | bit;
  return 0;
}

uint32_t CsrFile::read_raw(uint16_t addr) const {
  switch (addr) {
    case 0x300u:
      return (mstatus_ & (kMstatusMie | kMstatusMpie)) | kMstatusMpp;
    case 0x304u:
      return mie_;
    case 0x344u:
      return mip_;
    case 0x343u:
    case 0xF11u:
    case 0xF12u:
    case 0xF13u:
      return 0;
    case 0x301u:
      return 0x40001101u;
    case 0x305u:
      return mtvec_ & ~0x3u;
    case 0x340u:
      return mscratch_;
    case 0x341u:
      return mepc_ & ~0x3u;
    case 0x342u:
      return mcause_;
    case 0xB00u:
      return static_cast<uint32_t>(mcycle_);
    case 0xB02u:
      return static_cast<uint32_t>(minstret_);
    case 0xB80u:
      return static_cast<uint32_t>(mcycle_ >> 32);
    case 0xB82u:
      return static_cast<uint32_t>(minstret_ >> 32);
    case 0xF14u:
      return hart_id_;
    default:
      return 0;
  }
}

void CsrFile::write_raw(uint16_t addr, uint32_t value) {
  switch (addr) {
    case 0x300u:
      mstatus_ = (value & (kMstatusMie | kMstatusMpie)) | kMstatusMpp;
      break;
    case 0x304u:
      mie_ = value & 0x888;
      break;
    case 0x301u:
    case 0x343u:
    case 0x344u:
      break;
    case 0x305u:
      mtvec_ = value & ~0x3u;
      break;
    case 0x340u:
      mscratch_ = value;
      break;
    case 0x341u:
      mepc_ = value & ~0x3u;
      break;
    case 0x342u:
      mcause_ = value;
      break;
    case 0xB00u:
      mcycle_ = (mcycle_ & 0xFFFFFFFF00000000ull) | value;
      break;
    case 0xB02u:
      minstret_ = (minstret_ & 0xFFFFFFFF00000000ull) | value;
      break;
    case 0xB80u:
      mcycle_ = (mcycle_ & 0x00000000FFFFFFFFull) | (static_cast<uint64_t>(value) << 32);
      break;
    case 0xB82u:
      minstret_ = (minstret_ & 0x00000000FFFFFFFFull) | (static_cast<uint64_t>(value) << 32);
      break;
    default:
      break;
  }
}

void CsrFile::on_trap(uint32_t pc, TrapCause cause) {
  const uint32_t mie = (read_raw(0x300u) & kMstatusMie) ? kMstatusMpie : 0u;
  mstatus_ = (read_raw(0x300u) & ~kMstatusMie & ~kMstatusMpie) | mie | kMstatusMpp;
  mepc_ = pc & ~0x3u;
  mcause_ = static_cast<uint32_t>(cause);
}

uint32_t CsrFile::on_mret() {
  const uint32_t old = read_raw(0x300u);
  uint32_t next = old | kMstatusMpie | kMstatusMpp;
  if ((old & kMstatusMpie) != 0) {
    next |= kMstatusMie;
  } else {
    next &= ~kMstatusMie;
  }
  mstatus_ = next;
  return read_raw(0x341u);
}

void CsrFile::increment_retired(bool wrote_minstret) {
  ++mcycle_;
  if (!wrote_minstret) {
    ++minstret_;
  }
}

}  // namespace mcore
