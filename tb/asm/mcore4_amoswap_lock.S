// All four harts increment a shared counter under the same amoswap lock.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  li s0, 16
loop:
  la s1, spin_lock
1: li t0, 1
  amoswap.w.aq t1, t0, (s1)
  bnez t1, 1b
  la s2, in_critical
  lw t2, 0(s2)
  bnez t2, _fail
  sw t0, 0(s2)
  la s3, shared_count
  lw t2, 0(s3)
  addi t2, t2, 1
  sw t2, 0(s3)
  sw zero, 0(s2)
  amoswap.w.rl zero, zero, (s1)
  addi s0, s0, -1
  bnez s0, loop
  la s1, work_done
  li t0, 1
  amoadd.w zero, t0, (s1)
  bnez a0, 2f
1: lw t0, 0(s1)
  li t1, 4
  bne t0, t1, 1b
  la t0, shared_count
  lw t0, 0(t0)
  QCHECK t0, 64
2: MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 6
spin_lock: .word 0
in_critical: .word 0
shared_count: .word 0
work_done: .word 0
MCORE4_SHARED_BSS
