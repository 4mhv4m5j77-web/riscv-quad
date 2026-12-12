// Taken and untaken branches with signed and unsigned operands.
#include "common.inc"

.macro TEST_TAKEN op, lhs, rhs
  li t0, \lhs
  li t1, \rhs
  \op t0, t1, 1f
  j _fail
1:
  addi s0, s0, 1
.endm

.macro TEST_NOT_TAKEN op, lhs, rhs
  li t0, \lhs
  li t1, \rhs
  \op t0, t1, _fail
  addi s0, s0, 1
.endm

.section .text.start, "ax"
.global _start
_start:
  li s0, 0
  TEST_TAKEN beq, 5, 5
  TEST_NOT_TAKEN beq, 5, 6
  TEST_TAKEN bne, 5, 6
  TEST_NOT_TAKEN bne, 5, 5
  TEST_TAKEN blt, 0x80000000, 1
  TEST_NOT_TAKEN blt, 1, 0x80000000
  TEST_TAKEN bge, 1, 0x80000000
  TEST_NOT_TAKEN bge, 0x80000000, 1
  TEST_TAKEN bltu, 1, 0x80000000
  TEST_NOT_TAKEN bltu, 0x80000000, 1
  TEST_TAKEN bgeu, 0x80000000, 1
  TEST_NOT_TAKEN bgeu, 1, 0x80000000

  // Consecutive taken redirects.
  li t0, 9
  li t1, 9
  beq t0, t1, 1f
  j _fail
1:
  bne t0, x0, 2f
  j _fail
2:
  addi s0, s0, 1

  // A taken branch must squash the immediately following dependent writes.
  li s1, 0
  beq t0, t1, 3f
  addi s1, s1, 99
  addi s1, s1, 99
3:
  addi s1, s1, 1
  CHECK_EQ s1, 1
  add s0, s0, s1

  CHECK_EQ s0, 14
  PASS
  FAIL
