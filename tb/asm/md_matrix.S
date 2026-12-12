// Multiply and divide edge cases, including signed overflow and division by zero.
#include "common.inc"

.macro MD op, a, b, slot
  li t0, \a
  li t1, \b
  \op t2, t0, t1
  // Use the result in the next instruction to check forwarding.
  xori t3, t2, (0x51 + \slot)
  add s0, s0, t3
  lw t4, ((\slot & 3) * 4)(s1)
  xor s0, s0, t4
.endm

.section .text.start, "ax"
.global _start
_start:
  li s0, 0
  la s1, load_mix

  MD mul,     0,          0x80000000, 0
  MD mulh,    -1,         0x80000000, 1
  MD mulhsu,  -1,         0x80000000, 2
  MD mulhu,   0xffffffff, 0xffffffff, 3
  MD div,     0x80000000, -1,         4
  MD divu,    0x80000000, 0xffffffff, 5
  MD rem,     0x80000000, -1,         6
  MD remu,    0x80000000, 0xffffffff, 7

  MD mul,     0x7fffffff, 0xffff8000, 8
  MD mulh,    0x7fffffff, 0xffff8000, 9
  MD mulhsu,  0xffff8000, 0x7fffffff, 10
  MD mulhu,   0x80000000, 0x7fffffff, 11
  MD div,     7,          -3,         12
  MD divu,    0xffffffff, 3,          13
  MD rem,     -7,         3,          14
  MD remu,    0xffffffff, 3,          15

  MD div,     0x80000000, 0,          16
  MD divu,    0x12345678, 0,          17
  MD rem,     0x80000000, 0,          18
  MD remu,    0x89abcdef, 0,          19

  // Load an operand for a multiply, then use the product in an add.
  lw t0, 0(s1)
  li t1, -17
  mulh t2, t0, t1
  add t3, t2, t0
  xor s0, s0, t3
  lw t0, 4(s1)
  li t1, 13
  div t2, t0, t1
  sub t3, t2, t1
  add s0, s0, t3

  la t0, checksum
  sw s0, 0(t0)
  lw t1, 0(t0)
  bne t1, s0, _fail
  PASS
  FAIL

.section .rodata, "a"
.align 2
load_mix:
  .word 0x80000001, 0x7ffffffe, 0xffff8001, 0x13579bdf

.section .data, "aw"
.align 2
checksum: .word 0
