// Constrained LR/SC loop: every hart completes 16 increments.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  li s0, 16
  la s1, lrsc_count
1: lr.w t0, (s1)
  addi t0, t0, 1
  sc.w t1, t0, (s1)
  bnez t1, 1b
  addi s0, s0, -1
  bnez s0, 1b
  la s2, work_done
  li t0, 1
  amoadd.w zero, t0, (s2)
  bnez a0, 3f
2: lw t0, 0(s2)
  li t1, 4
  bne t0, t1, 2b
  lw t0, 0(s1)
  QCHECK t0, 64
3: MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 6
lrsc_count: .word 0
work_done: .word 0
MCORE4_SHARED_BSS
