// Check that SC still succeeds after evicting the reserved line in each bank.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  la s0, evict_area
  slli t0, a0, 4
  add s0, s0, t0
  li s1, 0x11223000
  add s1, s1, a0
  sw s1, 0(s0)
  lr.w t1, (s0)
  bne t1, s1, _fail
  li t2, 0x2000
  add t3, s0, t2
  lw t4, 0(t3)
  slli t2, t2, 1
  add t3, s0, t2
  lw t4, 0(t3)
  li t2, 0x6000
  add t3, s0, t2
  lw t4, 0(t3)
  li t2, 0xdecaf000
  add t2, t2, a0
  sc.w t3, t2, (s0)
  QCHECK t3, 0
  lw t4, 0(s0)
  bne t4, t2, _fail
  MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 13
evict_area: .space 0x6200
MCORE4_SHARED_BSS
