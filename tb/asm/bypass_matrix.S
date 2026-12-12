// Register forwarding across adjacent instructions and pipeline bubbles.
#include "common.inc"

.section .text.start, "ax"
.global _start
_start:
  li s0, 0
  li t1, 3
  li t4, 0

  // Forward an ALU result to rs1 or rs2 with zero, one or two instructions in between.
  addi t0, x0, 10
  add t2, t0, t1
  add s0, s0, t2

  addi t0, x0, 11
  add t2, t1, t0
  add s0, s0, t2

  addi t0, x0, 12
  addi t4, t4, 1
  add t2, t0, t1
  add s0, s0, t2

  addi t0, x0, 13
  addi t4, t4, 1
  add t2, t1, t0
  add s0, s0, t2

  addi t0, x0, 14
  addi t4, t4, 1
  addi t4, t4, 1
  add t2, t0, t1
  add s0, s0, t2

  addi t0, x0, 15
  addi t4, t4, 1
  addi t4, t4, 1
  add t2, t1, t0
  add s0, s0, t2

  // Use a loaded value in each operand, both immediately and after a gap.
  la t3, load_values
  lw t0, 0(t3)
  add t2, t0, t1
  add s0, s0, t2

  lw t0, 4(t3)
  add t2, t1, t0
  add s0, s0, t2

  lw t0, 8(t3)
  addi t4, t4, 1
  add t2, t0, t1
  add s0, s0, t2

  lw t0, 12(t3)
  addi t4, t4, 1
  add t2, t1, t0
  add s0, s0, t2

  lw t0, 16(t3)
  addi t4, t4, 1
  addi t4, t4, 1
  add t2, t0, t1
  add s0, s0, t2

  lw t0, 20(t3)
  addi t4, t4, 1
  addi t4, t4, 1
  add t2, t1, t0
  add s0, s0, t2

  CHECK_EQ s0, 222
  PASS
  FAIL

.section .rodata, "a"
.align 2
load_values:
  .word 16, 17, 18, 19, 20, 21
