// Immediate encodings, sign extension and writes to x0.
#include "common.inc"

.section .text.start, "ax"
.global _start
_start:
  lui s0, 0xabcde
  addi s0, s0, 0x123
  CHECK_EQ s0, 0xabcde123

  auipc s1, 0
  auipc s2, 0
  sub s2, s2, s1
  CHECK_EQ s2, 4
  add s1, s1, s2

  li s0, 0x80000000
  slti s1, s0, 1
  CHECK_EQ s1, 1
  slti s1, s0, -1
  CHECK_EQ s1, 1
  sltiu s1, s0, 1
  CHECK_EQ s1, 0
  sltiu s1, x0, -1
  CHECK_EQ s1, 1

  li s0, 1
  slli s1, s0, 0
  CHECK_EQ s1, 1
  slli s1, s0, 31
  CHECK_EQ s1, 0x80000000
  srli s1, s1, 31
  CHECK_EQ s1, 1
  li s0, 0x80000000
  srai s1, s0, 31
  CHECK_EQ s1, -1
  srai s1, s0, 0
  CHECK_EQ s1, 0x80000000

  addi x0, x0, 99
  lui x0, 0xfffff
  auipc x0, 0x12345
  add x0, s0, s1
  CHECK_EQ x0, 0

  fence
  // This core accepts fence with these unused fields set and treats it as a no-op.
  .word 0xeabf8f8f
  CHECK_EQ x0, 0

  PASS
  FAIL
