// Check how LR and SC set, replace and clear a reservation.
#include "common.inc"

.section .text.start, "ax"
.global _start
_start:
  la s0, lrsc_words
  addi s1, s0, 16
  addi s2, s0, 4

  // No reservation: fail, rd=1, and memory is untouched.
  li a0, 0x11111111
  sw a0, 0(s0)
  li a1, 0x22222222
  sc.w a2, a1, (s0)
  CHECK_EQ a2, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 0x11111111

  // Check a successful SC with acquire and release bits set.
  lr.w.aq a2, (s0)
  CHECK_EQ a2, 0x11111111
  li a1, 0x33333333
  sc.w.rl a2, a1, (s0)
  CHECK_EQ a2, 0
  lw a3, 0(s0)
  CHECK_EQ a3, 0x33333333

  // A store by this hart clears its reservation even on another line.
  lr.w a2, (s0)
  li a0, 0x44444444
  sw a0, 16(s0)
  li a1, 0x55555555
  sc.w a2, a1, (s0)
  CHECK_EQ a2, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 0x33333333
  lw a3, 16(s0)
  CHECK_EQ a3, 0x44444444

  // An AMO by this hart also clears its reservation.
  lr.w a2, (s0)
  li a0, 1
  amoadd.w a3, a0, (s1)
  li a1, 0x66666666
  sc.w a2, a1, (s0)
  CHECK_EQ a2, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 0x33333333

  // Reserve A, then B. SC to A should fail.
  lr.w a2, (s0)
  lr.w a2, (s1)
  li a1, 0x77777777
  sc.w a2, a1, (s0)
  CHECK_EQ a2, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 0x33333333

  // Repeat with SC to B. It should succeed.
  lr.w a2, (s0)
  lr.w a2, (s1)
  li a1, 0x88888888
  sc.w a2, a1, (s1)
  CHECK_EQ a2, 0
  lw a3, 16(s0)
  CHECK_EQ a3, 0x88888888

  // Two words in the same 16-byte line share a reservation.
  lr.w a2, (s0)
  li a1, 0x99999999
  sc.w a2, a1, (s2)
  CHECK_EQ a2, 0
  lw a3, 4(s0)
  CHECK_EQ a3, 0x99999999

  // Use each LR result immediately as rs1 or rs2. The store clears the last reservation.
  li s3, 7
  li a0, 0x10101010
  sw a0, 0(s0)
  lr.w a2, (s0)
  add a3, a2, s3
  CHECK_EQ a3, 0x10101017
  lr.w a2, (s0)
  add a3, s3, a2
  CHECK_EQ a3, 0x10101017
  sw x0, 20(s0)

  // Check forwarding from a successful SC to each operand. Its result is zero.
  li a1, 0x20202020
  lr.w a0, (s0)
  sc.w a2, a1, (s0)
  add a3, a2, s3
  CHECK_EQ a3, 7
  li a1, 0x30303030
  lr.w a0, (s0)
  sc.w a2, a1, (s0)
  add a3, s3, a2
  CHECK_EQ a3, 7
  lw a3, 0(s0)
  CHECK_EQ a3, 0x30303030

  PASS
  FAIL

.section .data, "aw"
.align 4
lrsc_words: .space 32
