// Illegal instruction encodings and their reported fault PCs.
#include "common.inc"
#include "trap_common.inc"

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER

  TRAP_WORD 0x0000057f, 2 // unknown opcode, rd=a0
  TRAP_WORD 0x04208533, 2 // OP: unsupported funct7
  TRAP_WORD 0x02009513, 2 // OP-IMM: bad shift funct7
  TRAP_WORD 0x0020a263, 2 // branch: reserved funct3
  TRAP_WORD 0x000c3503, 2 // load: reserved funct3, rd=a0
  TRAP_WORD 0x00bc3023, 2 // store: reserved funct3
  TRAP_WORD 0x0000100f, 2 // fence.i while Zifencei is absent
  TRAP_WORD 0x00004573, 2 // SYSTEM funct3=100, rd=a0

  // These instructions require both rd and rs1 to be zero.
  TRAP_WORD 0x00000573, 2 // ecall rd=a0
  TRAP_WORD 0x00008073, 2 // ecall rs1=x1
  TRAP_WORD 0x00100573, 2 // ebreak rd=a0
  TRAP_WORD 0x00108073, 2 // ebreak rs1=x1
  TRAP_WORD 0x30200573, 2 // mret rd=a0
  TRAP_WORD 0x30208073, 2 // mret rs1=x1
  TRAP_WORD 0x10500573, 2 // wfi rd=a0
  TRAP_WORD 0x10508073, 2 // wfi rs1=x1

  li t1, 0x12345678
  TRAP_WORD 0x7ff09573, 2 // csrrw a0, nonexistent, x1
  TRAP_WORD 0xf1109573, 2 // csrrw a0, mvendorid, x1 (RO)

  PASS
  STANDARD_TRAP_HANDLER
  FAIL
