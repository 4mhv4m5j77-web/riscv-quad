// Reserve A, then B in another bank. SC to A must fail before it reaches the cache.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  la s0, bank_words
  slli t0, a0, 4
  add s1, s0, t0                 // A in bank mhartid
  li s2, 0
1:
  beq s2, a0, 2f
  slli t0, s2, 4
  add s3, s0, t0                // B in every distinct bank
  lr.w t1, (s1)
  QCHECK t1, 0
  lr.w t2, (s3)
  QCHECK t2, 0
  li t3, 0xdeadbeef
  sc.w t4, t3, (s1)
  QCHECK t4, 1
  lw t5, 0(s1)
  bnez t5, _fail
2:
  addi s2, s2, 1
  li t0, 4
  blt s2, t0, 1b
  MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 6
bank_words: .space 64
MCORE4_SHARED_BSS
