// A remote store invalidates hart 0's reservation before an SC that discards its result.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start:
  csrr a0, mhartid
  la s0, target
  la s1, written
  beqz a0, reader
  li t0, 1
  bne a0, t0, finish
  li s2, 0xf0000110
1:lw t0, 0(s2)
  sltiu t0, t0, 16           // Hart 0 retires LR before its 16th instruction.
  bnez t0, 1b
  li t0, 42
  sw t0, 0(s0)
  sw t0, 0(s1)
  j finish
reader:
  lr.w t0, (s0)
  bnez t0, _fail
2:lw t1, 0(s1)
  beqz t1, 2b
  sc.w zero, zero, (s0)
  lw t1, 0(s0)
  QCHECK t1, 42
finish:
  MCORE4_FINISH
_fail:
  MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 4
target: .space 16
written: .word 0
MCORE4_SHARED_BSS
