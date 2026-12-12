// All nine word AMOs, including acquire and release encodings.
#include "common.inc"

.macro AMO_CASE op, initial, operand, expected
  li a0, \initial
  sw a0, 0(s0)
  li a1, \operand
  \op a2, a1, (s0)
  CHECK_EQ a2, \initial
  lw a3, 0(s0)
  CHECK_EQ a3, \expected
.endm

.section .text.start, "ax"
.global _start
_start:
  la s0, amo_word

  // Use the AMO result immediately, first as rs1 and then as rs2.
  li a0, 0x10
  sw a0, 0(s0)
  li s1, 3
  amoadd.w a1, s1, (s0)
  add a2, a1, s1
  CHECK_EQ a2, 0x13
  lw a3, 0(s0)
  CHECK_EQ a3, 0x13

  li a0, 0x20
  sw a0, 0(s0)
  amoswap.w a1, s1, (s0)
  add a2, s1, a1
  CHECK_EQ a2, 0x23
  lw a3, 0(s0)
  CHECK_EQ a3, 3

  AMO_CASE amoswap.w.aq, 5, 3, 3
  AMO_CASE amoswap.w, -5, -7, -7
  AMO_CASE amoswap.w, 0x80000000, 0xffffffff, 0xffffffff

  AMO_CASE amoadd.w.rl, 5, 3, 8
  AMO_CASE amoadd.w, -5, -7, -12
  AMO_CASE amoadd.w, 0x80000000, 0xffffffff, 0x7fffffff

  AMO_CASE amoxor.w.aqrl, 5, 3, 6
  AMO_CASE amoxor.w, -5, -7, 2
  AMO_CASE amoxor.w, 0x80000000, 0xffffffff, 0x7fffffff

  AMO_CASE amoor.w.aq, 5, 3, 7
  AMO_CASE amoor.w, -5, -7, -5
  AMO_CASE amoor.w, 0x80000000, 0x7fffffff, 0xffffffff

  AMO_CASE amoand.w.rl, 5, 3, 1
  AMO_CASE amoand.w, -5, -7, -7
  AMO_CASE amoand.w, 0x80000000, 0xffffffff, 0x80000000

  AMO_CASE amomin.w.aqrl, 5, 3, 3
  AMO_CASE amomin.w, -5, -7, -7
  AMO_CASE amomin.w, 0x80000000, 0xffffffff, 0x80000000

  AMO_CASE amomax.w.aq, 5, 3, 5
  AMO_CASE amomax.w, -5, -7, -5
  AMO_CASE amomax.w, 0x80000000, 0xffffffff, 0xffffffff

  AMO_CASE amominu.w.rl, 5, 3, 3
  AMO_CASE amominu.w, -5, -7, -7
  AMO_CASE amominu.w, 0x80000000, 0xffffffff, 0x80000000

  AMO_CASE amomaxu.w.aqrl, 5, 3, 5
  AMO_CASE amomaxu.w, -5, -7, -5
  AMO_CASE amomaxu.w, 0x80000000, 0xffffffff, 0xffffffff

  PASS
  FAIL

.section .data, "aw"
.align 4
amo_word: .word 0
