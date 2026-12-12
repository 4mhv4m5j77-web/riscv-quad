// Execute one RV32 instruction and record its architectural effects.
#include "hart.h"

#include <iomanip>
#include <iostream>

namespace mcore {

namespace {
uint32_t bits(uint32_t x, unsigned hi, unsigned lo) {
  return (x >> lo) & ((1u << (hi - lo + 1u)) - 1u);
}

uint32_t i_imm(uint32_t inst) { return sign_extend(inst >> 20, 12); }
uint32_t s_imm(uint32_t inst) { return sign_extend(((inst >> 25) << 5) | bits(inst, 11, 7), 12); }
uint32_t b_imm(uint32_t inst) {
  return sign_extend((bits(inst, 31, 31) << 12) | (bits(inst, 7, 7) << 11) |
                         (bits(inst, 30, 25) << 5) | (bits(inst, 11, 8) << 1),
                     13);
}
uint32_t u_imm(uint32_t inst) { return inst & 0xFFFFF000u; }
uint32_t j_imm(uint32_t inst) {
  return sign_extend((bits(inst, 31, 31) << 20) | (bits(inst, 19, 12) << 12) |
                         (bits(inst, 20, 20) << 11) | (bits(inst, 30, 21) << 1),
                     21);
}

uint32_t mul_hi_signed(uint32_t a, uint32_t b) {
  const int64_t prod = static_cast<int64_t>(as_i32(a)) * static_cast<int64_t>(as_i32(b));
  return static_cast<uint32_t>(static_cast<uint64_t>(prod) >> 32);
}

uint32_t mul_hi_su(uint32_t a, uint32_t b) {
  const int64_t prod = static_cast<int64_t>(as_i32(a)) * static_cast<int64_t>(static_cast<uint64_t>(b));
  return static_cast<uint32_t>(static_cast<uint64_t>(prod) >> 32);
}

uint32_t mul_hi_unsigned(uint32_t a, uint32_t b) {
  const uint64_t prod = static_cast<uint64_t>(a) * static_cast<uint64_t>(b);
  return static_cast<uint32_t>(prod >> 32);
}

bool writes_minstret(uint16_t csr) { return csr == 0xB02u || csr == 0xB82u; }

uint32_t rotate_right(uint32_t value, unsigned amount) {
  amount &= 31u;
  return (value >> amount) | (value << ((32u - amount) & 31u));
}

uint32_t count_zeros(uint32_t value, bool trailing) {
  unsigned n = 0;
  while (n < 32 && (value & (trailing ? (1u << n) : (0x80000000u >> n))) == 0) ++n;
  return n;
}

}  // namespace

Hart::Hart(uint32_t hart_id) : hart_id_(hart_id), regs_{}, csrs_(hart_id) {}

void Hart::reset(uint32_t pc_value) {
  regs_.fill(0);
  pc_ = pc_value;
  csrs_ = CsrFile(hart_id_);
  core_res_ = {};
  last_observation_ = {};
}

void Hart::set_x(unsigned idx, uint32_t value) {
  if (idx != 0 && idx < regs_.size()) {
    regs_[idx] = value;
  }
}

void Hart::write_reg(unsigned rd, uint32_t value, StepResult *result) {
  if (rd != 0) {
    regs_[rd] = value;
    result->rd = static_cast<int>(rd);
    result->rd_value = value;
  }
}

void Hart::disarm_reservation() { core_res_.armed = false; }

void Hart::record_observation(const StepResult &result, bool has_mem_op,
                              const StepMemOp &mem_op) {
  last_observation_ = {};
  last_observation_.pc = result.pc;
  last_observation_.inst = result.inst;
  last_observation_.retired = result.retired;
  last_observation_.rd_wen = result.rd >= 0;
  if (result.rd >= 0) {
    last_observation_.rd = static_cast<uint8_t>(result.rd);
    last_observation_.wdata = result.rd_value;
  }
  last_observation_.has_mem_op = has_mem_op;
  if (has_mem_op) {
    last_observation_.mem_op = mem_op;
  }
}

StepResult Hart::trap(uint32_t pc, uint32_t inst, TrapCause cause, std::ostream *trace) {
  csrs_.on_trap(pc, cause);
  pc_ = csrs_.read_raw(0x305u);
  StepResult result;
  result.trapped = true;
  result.cause = cause;
  result.pc = pc;
  result.inst = inst;
  record_observation(result);
  if (trace != nullptr) {
    *trace << "hart" << hart_id_ << " trap pc=0x" << hex32(pc)
           << " cause=" << static_cast<uint32_t>(cause) << "\n";
  }
  return result;
}

bool Hart::check_target(uint32_t target, uint32_t pc, uint32_t inst, StepResult *result, std::ostream
    *trace) {
  if ((target & 0x3u) != 0) {
    *result = trap(pc, inst, TrapCause::InstAddrMisaligned, trace);
    return false;
  }
  return true;
}

uint32_t Hart::interrupt_cause(uint32_t levels) {
  csrs_.set_levels(levels);
  return csrs_.interrupt_cause();
}

StepResult Hart::step(MemPort &mem, std::ostream *trace, uint32_t levels) {
  if (uint32_t cause = interrupt_cause(levels))
    return trap(pc_, 0, static_cast<TrapCause>(cause), trace);
  return execute(mem, levels, trace);
}

StepResult Hart::execute(MemPort &mem, uint32_t levels, std::ostream *trace) {
  csrs_.set_levels(levels);
  const uint32_t pc = pc_;
  const MemResult fetch = mem.fetch32(pc);
  if (!fetch.ok) {
    return trap(pc, 0, fetch.cause, trace);
  }
  const uint32_t inst = fetch.value;
  StepResult result;
  result.pc = pc;
  result.inst = inst;

  const uint32_t opcode = bits(inst, 6, 0);
  const unsigned rd = bits(inst, 11, 7);
  const unsigned funct3 = bits(inst, 14, 12);
  const unsigned rs1 = bits(inst, 19, 15);
  const unsigned rs2 = bits(inst, 24, 20);
  const unsigned funct7 = bits(inst, 31, 25);
  const uint32_t a = regs_[rs1];
  const uint32_t b = regs_[rs2];
  uint32_t next_pc = pc + 4u;
  bool wrote_minstret_ctr = false;
  bool has_mem_op = false;
  StepMemOp mem_op;

  auto illegal = [&]() { return trap(pc, inst, TrapCause::IllegalInst, trace); };
  auto retire = [&]() {
    pc_ = next_pc;
    regs_[0] = 0;
    csrs_.increment_retired(wrote_minstret_ctr);
    mem.retire(hart_id_);
    result.retired = true;
    record_observation(result, has_mem_op, mem_op);
    if (trace != nullptr) {
      *trace << "hart" << hart_id_ << " pc=0x" << hex32(pc) << " inst=0x" << hex32(inst);
      if (result.rd >= 0) {
        *trace << " rd=x" << result.rd << " val=0x" << hex32(result.rd_value);
      }
      *trace << "\n";
    }
    return result;
  };

  switch (opcode) {
    case 0x37u:
      write_reg(rd, u_imm(inst), &result);
      return retire();
    case 0x17u:
      write_reg(rd, add_u32(pc, u_imm(inst)), &result);
      return retire();
    case 0x6Fu: {
      const uint32_t target = add_u32(pc, j_imm(inst));
      if (!check_target(target, pc, inst, &result, trace)) {
        return result;
      }
      write_reg(rd, pc + 4u, &result);
      next_pc = target;
      return retire();
    }
    case 0x67u: {
      if (funct3 != 0) {
        return illegal();
      }
      const uint32_t target = add_u32(a, i_imm(inst)) & ~1u;
      if (!check_target(target, pc, inst, &result, trace)) {
        return result;
      }
      write_reg(rd, pc + 4u, &result);
      next_pc = target;
      return retire();
    }
    case 0x63u: {
      bool take = false;
      switch (funct3) {
        case 0: take = a == b; break;
        case 1: take = a != b; break;
        case 4: take = as_i32(a) < as_i32(b); break;
        case 5: take = as_i32(a) >= as_i32(b); break;
        case 6: take = a < b; break;
        case 7: take = a >= b; break;
        default: return illegal();
      }
      if (take) {
        const uint32_t target = add_u32(pc, b_imm(inst));
        if (!check_target(target, pc, inst, &result, trace)) {
          return result;
        }
        next_pc = target;
      }
      return retire();
    }
    case 0x03u: {
      MemSize size = MemSize::Word;
      bool sign = false;
      switch (funct3) {
        case 0: size = MemSize::Byte; sign = true; break;
        case 1: size = MemSize::Half; sign = true; break;
        case 2: size = MemSize::Word; break;
        case 4: size = MemSize::Byte; break;
        case 5: size = MemSize::Half; break;
        default: return illegal();
      }
      const uint32_t addr = add_u32(a, i_imm(inst));
      const MemResult lr = mem.load(hart_id_, addr, size);
      if (!lr.ok) {
        return trap(pc, inst, lr.cause, trace);
      }
      has_mem_op = true;
      mem_op.addr = addr;
      uint32_t value = lr.value;
      if (sign && size == MemSize::Byte) {
        value = sign_extend(value & 0xFFu, 8);
      } else if (sign && size == MemSize::Half) {
        value = sign_extend(value & 0xFFFFu, 16);
      }
      write_reg(rd, value, &result);
      return retire();
    }
    case 0x23u: {
      MemSize size = MemSize::Word;
      switch (funct3) {
        case 0: size = MemSize::Byte; break;
        case 1: size = MemSize::Half; break;
        case 2: size = MemSize::Word; break;
        default: return illegal();
      }
      const uint32_t addr = add_u32(a, s_imm(inst));
      const StoreResult sr = mem.store(hart_id_, addr, size, b);
      if (!sr.ok) {
        return trap(pc, inst, sr.cause, trace);
      }
      const uint32_t byte_offset = addr & 0x3u;
      const uint32_t byte_count = static_cast<uint32_t>(size);
      has_mem_op = true;
      mem_op.is_store = true;
      mem_op.addr = addr & ~0x3u;
      mem_op.wdata = b << (8u * byte_offset);
      mem_op.wstrb = ((1u << byte_count) - 1u) << byte_offset;
      uint32_t lane_mask = 0;
      for (uint32_t lane = 0; lane < 4u; ++lane) {
        if ((mem_op.wstrb & (1u << lane)) != 0) {
          lane_mask |= 0xFFu << (8u * lane);
        }
      }
      mem_op.wdata &= lane_mask;
      disarm_reservation();
      return retire();
    }
    case 0x13u: {
      const uint32_t shamt = bits(inst, 24, 20);
      switch (funct3) {
        case 0: write_reg(rd, add_u32(a, i_imm(inst)), &result); break;
        case 2: write_reg(rd, as_i32(a) < as_i32(i_imm(inst)) ? 1u : 0u, &result); break;
        case 3: write_reg(rd, a < i_imm(inst) ? 1u : 0u, &result); break;
        case 4: write_reg(rd, a ^ i_imm(inst), &result); break;
        case 6: write_reg(rd, a | i_imm(inst), &result); break;
        case 7: write_reg(rd, a & i_imm(inst), &result); break;
        case 1:
          switch (inst >> 20) {
            case 0x600: write_reg(rd, count_zeros(a, false), &result); break;
            case 0x601: write_reg(rd, count_zeros(a, true), &result); break;
            case 0x602: {
              uint32_t n = 0;
              for (uint32_t v = a; v; v &= v - 1u) ++n;
              write_reg(rd, n, &result);
              break;
            }
            case 0x604: write_reg(rd, sign_extend(a & 0xffu, 8), &result); break;
            case 0x605: write_reg(rd, sign_extend(a & 0xffffu, 16), &result); break;
            default:
              if (funct7 != 0) return illegal();
              write_reg(rd, a << shamt, &result);
          }
          break;
        case 5:
          if (funct7 == 0) {
            write_reg(rd, a >> shamt, &result);
          } else if (funct7 == 0x20u) {
            write_reg(rd, static_cast<uint32_t>(as_i32(a) >> shamt), &result);
          } else if (funct7 == 0x30u) {
            write_reg(rd, rotate_right(a, shamt), &result);
          } else if ((inst >> 20) == 0x287u) {
            uint32_t value = 0;
            for (unsigned shift = 0; shift < 32; shift += 8)
              if ((a >> shift) & 0xffu) value |= 0xffu << shift;
            write_reg(rd, value, &result);
          } else if ((inst >> 20) == 0x698u) {
            write_reg(rd, (a << 24) | ((a & 0xff00u) << 8) |
                          ((a >> 8) & 0xff00u) | (a >> 24), &result);
          } else {
            return illegal();
          }
          break;
        default:
          return illegal();
      }
      return retire();
    }
    case 0x33u: {
      // zext.h requires rs2 = x0.
      uint32_t bv = 0;
      bool is_b = true;
      switch ((funct7 << 3) | funct3) {
        case (0x10 << 3) | 2: bv = (a << 1) + b; break;
        case (0x10 << 3) | 4: bv = (a << 2) + b; break;
        case (0x10 << 3) | 6: bv = (a << 3) + b; break;
        case (0x20 << 3) | 7: bv = a & ~b; break;
        case (0x20 << 3) | 6: bv = a | ~b; break;
        case (0x20 << 3) | 4: bv = ~(a ^ b); break;
        case (0x05 << 3) | 6: bv = as_i32(a) > as_i32(b) ? a : b; break;
        case (0x05 << 3) | 7: bv = a > b ? a : b; break;
        case (0x05 << 3) | 4: bv = as_i32(a) < as_i32(b) ? a : b; break;
        case (0x05 << 3) | 5: bv = a < b ? a : b; break;
        case (0x30 << 3) | 1: bv = rotate_right(a, 32u - (b & 31u)); break;
        case (0x30 << 3) | 5: bv = rotate_right(a, b); break;
        case (0x04 << 3) | 4:
          if (rs2 != 0) return illegal();
          bv = a & 0xffffu;
          break;
        default: is_b = false; break;
      }
      if (is_b) {
        write_reg(rd, bv, &result);
        return retire();
      }
      if (funct7 == 0x01u) {
        switch (funct3) {
          case 0: write_reg(rd, static_cast<uint32_t>(static_cast<uint64_t>(a) * b), &result); break;
          case 1: write_reg(rd, mul_hi_signed(a, b), &result); break;
          case 2: write_reg(rd, mul_hi_su(a, b), &result); break;
          case 3: write_reg(rd, mul_hi_unsigned(a, b), &result); break;
          case 4:
            if (b == 0) write_reg(rd, 0xFFFFFFFFu, &result);
            else if (a == 0x80000000u && b == 0xFFFFFFFFu) write_reg(rd, 0x80000000u, &result);
            else write_reg(rd, static_cast<uint32_t>(as_i32(a) / as_i32(b)), &result);
            break;
          case 5:
            write_reg(rd, b == 0 ? 0xFFFFFFFFu : a / b, &result);
            break;
          case 6:
            if (b == 0) write_reg(rd, a, &result);
            else if (a == 0x80000000u && b == 0xFFFFFFFFu) write_reg(rd, 0, &result);
            else write_reg(rd, static_cast<uint32_t>(as_i32(a) % as_i32(b)), &result);
            break;
          case 7:
            write_reg(rd, b == 0 ? a : a % b, &result);
            break;
          default:
            return illegal();
        }
        return retire();
      }
      if (funct7 != 0 && funct7 != 0x20u) {
        return illegal();
      }
      switch (funct3) {
        case 0: write_reg(rd, funct7 == 0x20u ? a - b : add_u32(a, b), &result); break;
        case 1:
          if (funct7 != 0) return illegal();
          write_reg(rd, a << (b & 0x1Fu), &result);
          break;
        case 2:
          if (funct7 != 0) return illegal();
          write_reg(rd, as_i32(a) < as_i32(b) ? 1u : 0u, &result);
          break;
        case 3:
          if (funct7 != 0) return illegal();
          write_reg(rd, a < b ? 1u : 0u, &result);
          break;
        case 4:
          if (funct7 != 0) return illegal();
          write_reg(rd, a ^ b, &result);
          break;
        case 5:
          write_reg(rd, funct7 == 0x20u ? static_cast<uint32_t>(as_i32(a) >> (b & 0x1Fu)) : a >> (b &
              0x1Fu), &result);
          break;
        case 6:
          if (funct7 != 0) return illegal();
          write_reg(rd, a | b, &result);
          break;
        case 7:
          if (funct7 != 0) return illegal();
          write_reg(rd, a & b, &result);
          break;
        default:
          return illegal();
      }
      return retire();
    }
    case 0x0Fu:
      if (funct3 == 0) {
        return retire();
      }
      if (funct3 == 1) {
        return illegal();
      }
      return illegal();
    case 0x73u: {
      if (funct3 == 0) {
        if (inst == 0x00000073u) return trap(pc, inst, TrapCause::EcallM, trace);
        if (inst == 0x00100073u) return trap(pc, inst, TrapCause::Breakpoint, trace);
        if (inst == 0x30200073u) {
          disarm_reservation();
          next_pc = csrs_.on_mret();
          return retire();
        }
        if (inst == 0x10500073u) {
          return retire();
        }
        return illegal();
      }
      const uint16_t csr = static_cast<uint16_t>(inst >> 20);
      const uint32_t zimm = rs1;
      bool needs_read = true;
      bool needs_write = false;
      uint32_t write_value = 0;
      switch (funct3) {
        case 1:
          needs_read = rd != 0;
          needs_write = true;
          write_value = a;
          break;
        case 2:
          needs_write = rs1 != 0;
          write_value = csrs_.read_raw(csr) | a;
          break;
        case 3:
          needs_write = rs1 != 0;
          write_value = csrs_.read_raw(csr) & ~a;
          break;
        case 5:
          needs_read = rd != 0;
          needs_write = true;
          write_value = zimm;
          break;
        case 6:
          needs_write = zimm != 0;
          write_value = csrs_.read_raw(csr) | zimm;
          break;
        case 7:
          needs_write = zimm != 0;
          write_value = csrs_.read_raw(csr) & ~zimm;
          break;
        default:
          return illegal();
      }
      if ((needs_read && !csrs_.can_read(csr)) || (needs_write && !csrs_.can_write(csr))) {
        return illegal();
      }
      const uint32_t old = needs_read ? csrs_.read_raw(csr) : 0;
      if (needs_write) {
        csrs_.write_raw(csr, write_value);
        wrote_minstret_ctr = writes_minstret(csr);
      }
      if (rd != 0 && needs_read) {
        write_reg(rd, old, &result);
      }
      return retire();
    }
    case 0x2Fu: {
      if (funct3 != 2) {
        return illegal();
      }
      const uint32_t funct5 = bits(inst, 31, 27);
      const uint32_t addr = a;
      if (funct5 == 0x02u) {
        if (rs2 != 0) {
          return illegal();
        }
        const MemResult lr = mem.lr(hart_id_, addr);
        if (!lr.ok) {
          return trap(pc, inst, lr.cause, trace);
        }
        core_res_ = {true, line_addr(addr)};
        has_mem_op = true;
        mem_op.addr = addr;
        write_reg(rd, lr.value, &result);
        return retire();
      }
      if (funct5 == 0x03u) {
        const StoreResult check = mem.check_sc_addr(addr);
        if (!check.ok) {
          return trap(pc, inst, check.cause, trace);
        }
        if (!core_res_.armed || core_res_.line != line_addr(addr)) {
          write_reg(rd, 1u, &result);
          disarm_reservation();
          return retire();
        }
        const MemResult sc = mem.sc(hart_id_, addr, b);
        if (!sc.ok) {
          return trap(pc, inst, sc.cause, trace);
        }
        write_reg(rd, sc.value, &result);
        // An SC that fails in the core never reaches the bank. Once it reaches
        // the bank, count one service event even if the bank rejects it.
        has_mem_op = true;
        mem_op.addr = addr;
        if (sc.value == 0) {
          mem_op.is_store = true;
          mem_op.wdata = b;
          mem_op.wstrb = 0xFu;
        }
        disarm_reservation();
        return retire();
      }
      AmoOp op = AmoOp::Swap;
      switch (funct5) {
        case 0x01u: op = AmoOp::Swap; break;
        case 0x00u: op = AmoOp::Add; break;
        case 0x04u: op = AmoOp::Xor; break;
        case 0x0Cu: op = AmoOp::And; break;
        case 0x08u: op = AmoOp::Or; break;
        case 0x10u: op = AmoOp::Min; break;
        case 0x14u: op = AmoOp::Max; break;
        case 0x18u: op = AmoOp::Minu; break;
        case 0x1Cu: op = AmoOp::Maxu; break;
        default: return illegal();
      }
      const MemResult ar = mem.amo(hart_id_, addr, op, b);
      if (!ar.ok) {
        return trap(pc, inst, ar.cause, trace);
      }
      uint32_t amo_value = ar.value;
      switch (op) {
        case AmoOp::Swap: amo_value = b; break;
        case AmoOp::Add: amo_value = add_u32(ar.value, b); break;
        case AmoOp::Xor: amo_value = ar.value ^ b; break;
        case AmoOp::And: amo_value = ar.value & b; break;
        case AmoOp::Or: amo_value = ar.value | b; break;
        case AmoOp::Min: amo_value = as_i32(ar.value) < as_i32(b) ? ar.value : b; break;
        case AmoOp::Max: amo_value = as_i32(ar.value) > as_i32(b) ? ar.value : b; break;
        case AmoOp::Minu: amo_value = ar.value < b ? ar.value : b; break;
        case AmoOp::Maxu: amo_value = ar.value > b ? ar.value : b; break;
      }
      has_mem_op = true;
      mem_op.is_store = true;
      mem_op.addr = addr;
      mem_op.wdata = amo_value;
      mem_op.wstrb = 0xFu;
      write_reg(rd, ar.value, &result);
      disarm_reservation();
      return retire();
    }
    default:
      return illegal();
  }
}

}  // namespace mcore
