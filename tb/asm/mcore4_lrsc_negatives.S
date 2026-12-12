// Check which competing writes invalidate an LR before its SC.
#include "mcore4_common.inc"
.macro NEG_ARM epoch
  sw zero, 0(s3)
  li t0, \epoch
  sw t0, 0(s1)
  lw t0, 0(s4)
  addi t0, t0, 64
  sw t0, 0(s3)                  // last own store before LR/SC
  lr.w t1, (s0)
.endm

.macro NEG_WAIT_LR
7: lw t4, 0(s2)
  beqz t4, 7b
8: lw t0, 0(s3)
  bltu t0, t4, 8b               // hart 0 has retired LR before B writes X
.endm

.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  beqz a0, h0
  li t0, 1
  beq a0, t0, h1
  j observer
h0:
  la s0, target
  li t0, 0x100
  sw t0, 0(s0)
  la s1, phase
  li t0, 1
  sw t0, 0(s1)
  la s2, ready0
  sw t0, 0(s2)
1: la t2, ready1
  lw t3, 0(t2)
  beqz t3, 1b
  la t2, sc_go
  sw t0, 0(t2)
  lr.w t1, (s0)
  li t2, 128
9: addi t2, t2, -1
  bnez t2, 9b
  li t4, 0x101
  sc.w t5, t4, (s0)
  la t2, result0
  sw t5, 0(t2)
2: la t2, result1_done
  lw t3, 0(t2)
  beqz t3, 2b
  la t2, result1
  lw t3, 0(t2)
  add t3, t3, t5
  QCHECK t3, 1                 // exactly one success

  la s3, retire_threshold
  li s4, 0xf0000110             // hart 0's live commit counter
  // Other-hart plain store HIT invalidates this reservation.
  NEG_ARM 2
3: la t2, invalid_done
  lw t3, 0(t2)
  li t4, 2
  bne t3, t4, 3b
  li t4, 0x201
  sc.w t5, t4, (s0)
  QCHECK t5, 1

  // Other-hart AMO HIT invalidation.
  NEG_ARM 3
4: lw t3, 0(t2)
  li t4, 3
  bne t3, t4, 4b
  li t4, 0x301
  sc.w t5, t4, (s0)
  QCHECK t5, 1

  // Other-hart successful SC HIT invalidation.
  NEG_ARM 4
5: lw t3, 0(t2)
  li t4, 4
  bne t3, t4, 5b
  li t4, 0x401
  sc.w t5, t4, (s0)
  QCHECK t5, 1
  li t0, 5
  sw t0, 0(s1)
  j finish

h1:
  la s1, phase
  la s2, retire_threshold
  li s3, 0xf0000110
1: lw t0, 0(s1)
  li t1, 1
  bne t0, t1, 1b
  la s0, target
  la t3, ready1
  sw t1, 0(t3)
2: la t3, sc_go
  lw t4, 0(t3)
  beqz t4, 2b
  lr.w t2, (s0)
  li t3, 128
9: addi t3, t3, -1
  bnez t3, 9b
  li t4, 0x102
  sc.w t5, t4, (s0)
  la t3, result1
  sw t5, 0(t3)
  la t3, result1_done
  sw t1, 0(t3)
3: lw t0, 0(s1)
  li t1, 2
  bne t0, t1, 3b
  NEG_WAIT_LR
  li t4, 0x200
  sw t4, 0(s0)
  la t3, invalid_done
  sw t1, 0(t3)
4: lw t0, 0(s1)
  li t1, 3
  bne t0, t1, 4b
  NEG_WAIT_LR
  li t4, 1
  amoadd.w zero, t4, (s0)
  sw t1, 0(t3)
5: lw t0, 0(s1)
  li t1, 4
  bne t0, t1, 5b
  NEG_WAIT_LR
  lr.w t4, (s0)
  addi t4, t4, 1
  sc.w t5, t4, (s0)
  QCHECK t5, 0
  sw t1, 0(t3)
6: lw t0, 0(s1)
  li t1, 5
  bne t0, t1, 6b
  j finish
observer:
  la t0, phase
1: lw t1, 0(t0)
  li t2, 5
  bne t1, t2, 1b
finish: MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 6
target: .word 0
phase: .word 0
ready0: .word 0
ready1: .word 0
sc_go: .word 0
result0: .word 0
result1: .word 0
result1_done: .word 0
invalid_done: .word 0
.align 6
retire_threshold: .word 0
MCORE4_SHARED_BSS
