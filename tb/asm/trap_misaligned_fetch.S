// Misaligned branch and jump targets trap before fetching.
#include "common.inc"
#include "trap_common.inc"

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER

  li a0, 0x5a5aa5a5
  li s0, 0
  la s1, bad_jal
  la s2, after_jal
bad_jal:
  .word 0x0020056f // jal a0, +2: trap on the jal, link unwritten
after_jal:
  CHECK_EQ a0, 0x5a5aa5a5

  li a0, 0x5a5aa5a5
  li s0, 0
  la s1, bad_jalr
  la s2, after_jalr
  la t1, aligned_jalr_target
  addi t1, t1, 3 // jalr clears bit 0, leaving bit 1 set
bad_jalr:
  jalr a0, 0(t1)
after_jalr:
  CHECK_EQ a0, 0x5a5aa5a5

  li s0, 0
  la s1, bad_branch
  la s2, after_branch
bad_branch:
  .word 0x00000163 // beq x0,x0,+2: taken misaligned target
after_branch:

  // The same +2 target is harmless when the branch is not taken.
  .word 0x00001163 // bne x0,x0,+2
  addi s5, x0, 1
  CHECK_EQ s5, 1
  PASS

.align 2
aligned_jalr_target:
  j _fail
  STANDARD_TRAP_HANDLER
  FAIL
