// Machine CSR reads, writes, counters and hart identity.
#include "common.inc"
.option arch, +zicsr

.section .text.start, "ax"
.global _start
_start:
  // Run this program with hart IDs 0 and 2 and compare the stored ID with the model.
  csrr a0, mhartid
  la a1, hart_id_observed
  sw a0, 0(a1)
  lw a2, 0(a1)
  bne a0, a2, _fail

  // The destination gets the old CSR value on a write, set or clear.
  li a1, 0x12340000
  csrrw a0, mscratch, a1
  CHECK_EQ a0, 0
  csrr a0, mscratch
  CHECK_EQ a0, 0x12340000
  li a1, 0x00005678
  csrrs a0, mscratch, a1
  CHECK_EQ a0, 0x12340000
  csrr a0, mscratch
  CHECK_EQ a0, 0x12345678
  li a1, 0x00340070
  csrrc a0, mscratch, a1
  CHECK_EQ a0, 0x12345678
  csrr a0, mscratch
  CHECK_EQ a0, 0x12005608

  // Repeat with immediate operands.
  csrrwi a0, mscratch, 31
  CHECK_EQ a0, 0x12005608
  csrrsi a0, mscratch, 16
  CHECK_EQ a0, 31
  csrrci a0, mscratch, 3
  CHECK_EQ a0, 31
  csrr a0, mscratch
  CHECK_EQ a0, 28

  // A zero mask leaves mepc unchanged.
  li a1, 0x1237
  csrw mepc, a1
  csrrs a0, mepc, x0
  CHECK_EQ a0, 0x1234
  csrrc a0, mepc, x0
  CHECK_EQ a0, 0x1234
  csrrsi a0, mepc, 0
  CHECK_EQ a0, 0x1234
  csrrci a0, mepc, 0
  CHECK_EQ a0, 0x1234
  csrr a0, mepc
  CHECK_EQ a0, 0x1234

  // Check which bits software can change.
  li a1, 0x2347
  csrw mtvec, a1
  csrr a0, mtvec
  CHECK_EQ a0, 0x2344
  li a1, -1
  csrw mstatus, a1
  csrr a0, mstatus
  CHECK_EQ a0, 0x00001888
  csrw mtval, a1
  csrr a0, mtval
  CHECK_EQ a0, 0
  csrrw a0, misa, a1
  CHECK_EQ a0, 0x40001101
  csrr a0, misa
  CHECK_EQ a0, 0x40001101
  csrw mie, a1
  csrr a0, mie
  CHECK_EQ a0, 0x888
  csrw mip, a1
  csrr a0, mip
  CHECK_EQ a0, 0
  li a1, 0xa5a55a5a
  csrw mscratch, a1
  csrr a0, mscratch
  CHECK_EQ a0, 0xa5a55a5a

  // Read back each counter after writing its low and high halves.
  csrw mcycleh, x0
  li a1, 100
  csrw mcycle, a1
  csrr a0, mcycle
  bltu a0, a1, _fail
  li a2, 200
  bgeu a0, a2, _fail
  csrr a0, mcycleh
  CHECK_EQ a0, 0

  csrw minstreth, x0
  li a1, 100
  csrw minstret, a1
  csrr a0, minstret
  bltu a0, a1, _fail
  li a2, 120
  bgeu a0, a2, _fail
  csrr a0, minstreth
  CHECK_EQ a0, 0

  // A retiring older instruction can carry into minstreth during the second
  // low-half write. The checker predicts each read, including the following one.
  li a1, -1
  .balign 16
  csrw minstreth, zero
  csrw minstret, a1
  csrw minstret, zero
  csrr a0, minstreth
  csrr a2, minstreth
  bne a0, a2, _fail
  sltiu a2, a0, 2
  beqz a2, _fail

  PASS
  FAIL

.section .data, "aw"
.align 2
hart_id_observed: .word -1
