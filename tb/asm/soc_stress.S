// Dirty every set before mixing loads, writes and atomics over an 8 KiB working set.
#include "common.inc"
.option arch, +a

.section .text.start, "ax"
.global _start
_start:
  la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  la s0, stress_data
  li s1, 512                 // 512 lines = 8 KiB, larger than either default L1
  li s2, 0
  li s3, 0x13579bdf

// Dirty every line using a stride that cycles through all cache sets.
.Lfill:
  sw s3, 0(s0)
  lw t0, 0(s0)
  bne t0, s3, _fail
  addi s0, s0, 16
  addi s2, s2, 1
  addi s3, s3, 0x31
  blt s2, s1, .Lfill

// Pseudo-random word accesses, interleaved with atomics on one hot line.
// The LCG mask confines accesses to the same 8 KiB DDR working set.
  la s0, stress_data
  la s4, atomic_hot
  li s5, 0
  sw zero, 0(s4)
  li s2, 256
  li s3, 0x5eed1234
.Lrandom:
  li t0, 1664525
  mul s3, s3, t0
  li t0, 1013904223
  add s3, s3, t0
  li t0, 0x1ffc
  and t1, s3, t0
  add t2, s0, t1
  sw s3, 0(t2)
  lw t3, 0(t2)
  bne t3, s3, _fail
  li t4, 1
  amoadd.w t5, t4, (s4)
  addi s5, s5, 1
  addi s2, s2, -1
  bnez s2, .Lrandom
  lw t0, 0(s4)
  bne t0, s5, _fail

// More than 4 KiB of sequentially executed code forces I$ capacity misses.
  li s6, 0
  .rept 1152
    addi s6, s6, 1
  .endr
  li t0, 1152
  bne s6, t0, _fail
  PASS
  FAIL

.section .bss.ddr, "aw", @nobits
.align 4
stress_data: .space 8192
.align 4
atomic_hot: .space 16
