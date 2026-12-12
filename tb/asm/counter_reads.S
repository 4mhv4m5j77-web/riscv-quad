// Read counters through straight-line code, a redirect, a cache miss and a low-half carry.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start:
  csrr s7, minstret              // No older instruction can have retired.
  bnez s7, _fail
  csrr a0, mhartid
  csrr s0, minstret
  addi s1, s0, 1
  csrr s2, minstret
  j 1f
  j _fail
1:
  la t0, words
  lw t1, 0(t0)
  csrr s3, minstret
  li t2, -2
  csrw minstret, t2
  addi t3, t1, 1
  addi t3, t3, 1
  csrr s4, minstreth
  csrr s5, minstret
  li t2, -2
  csrw mcycle, t2
  nop
  nop
  csrr s6, mcycleh
  QCHECK s6, 1
  csrr s6, mcycle
  li s0, 0xf0000100
  lw t1, 0(s0)
  QCHECK t1, 4
  lw t1, 4(s0)
  QCHECK t1, 4
  lw t1, 8(s0)
  QCHECK t1, 0
  li t1, 9
  sw t1, 0x80(s0)
  lw t1, 0x80(s0)
  QCHECK t1, 9
  MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.balign 16
words: .word 0
MCORE4_SHARED_BSS
