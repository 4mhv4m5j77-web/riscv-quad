// Direct and indirect jumps, link values and wrong-path work.
#include "common.inc"

.section .text.start, "ax"
.global _start
_start:
  li s0, 0

  jal t0, jal_target
after_jal:
  addi s0, s0, 1

  // The odd, immediately-produced base exercises jalr bypass and LSB clearing.
  la t0, jalr_target
  addi t0, t0, 1
  jalr t1, 0(t0)
after_jalr:
  addi s0, s0, 1

  jal ra, function
after_call:
  CHECK_EQ s1, 0x123
  addi s0, s0, 1

  jal x0, jal_x0_target
  addi s0, s0, 99
jal_x0_target:
  addi s0, s0, 1
  CHECK_EQ s0, 4
  PASS

jal_target:
  la t2, after_jal
  bne t0, t2, _fail
  jal x0, after_jal

jalr_target:
  la t2, after_jalr
  bne t1, t2, _fail
  jalr x0, 0(t1)

function:
  li s1, 0x123
  jalr x0, 0(ra)

  FAIL
