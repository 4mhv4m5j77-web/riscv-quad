// An emulated competing hart invalidates reservations between LR and SC.
#include "common.inc"
#include "atomic_inject.inc"

.section .text.start, "ax"
.global _start
_start:
  la s0, phantom_words

  // Other-hart store to the reserved line invalidates hart 0.
  li a0, 10
  sw a0, 0(s0)
  addi a4, s0, 0
  li a5, 20
  INJECT_CONFIG a4, a5
  lr.w a1, (s0)
  INJECT_TRIGGER INJECT_STORE
  li a2, 30
  sc.w a3, a2, (s0)
  CHECK_EQ a3, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 20

  // Other-hart AMO is one fused RMW and invalidates the line.
  li a0, 5
  sw a0, 0(s0)
  li a5, 3
  INJECT_CONFIG a4, a5
  lr.w a1, (s0)
  INJECT_TRIGGER INJECT_AMOADD
  li a2, 31
  sc.w a3, a2, (s0)
  CHECK_EQ a3, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 8

  // A phantom successful SC clears the DUT's reservation.
  li a0, 40
  sw a0, 0(s0)
  li a5, 41
  INJECT_CONFIG a4, a5
  INJECT_TRIGGER INJECT_LR
  lr.w a1, (s0)
  INJECT_TRIGGER INJECT_SC_SUCCESS
  li a2, 42
  sc.w a3, a2, (s0)
  CHECK_EQ a3, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 41

  // A write to a different 16-byte line does not invalidate hart 0.
  li a0, 50
  sw a0, 0(s0)
  addi a4, s0, 16
  li a5, 51
  INJECT_CONFIG a4, a5
  lr.w.aq a1, (s0)
  INJECT_TRIGGER INJECT_STORE
  li a2, 52
  sc.w.rl a3, a2, (s0)
  CHECK_EQ a3, 0
  lw a3, 0(s0)
  CHECK_EQ a3, 52
  lw a3, 16(s0)
  CHECK_EQ a3, 51

  // LR/LR/SC/SC ordering 1: DUT SC wins, phantom SC must fail.
  li a0, 60
  sw a0, 0(s0)
  addi a4, s0, 0
  li a5, 62
  INJECT_CONFIG a4, a5
  lr.w a1, (s0)
  INJECT_TRIGGER INJECT_LR
  li a2, 61
  sc.w a3, a2, (s0)
  CHECK_EQ a3, 0
  INJECT_TRIGGER INJECT_SC_FAIL
  lw a3, 0(s0)
  CHECK_EQ a3, 61

  // Mirrored winner: phantom SC lands first, so DUT SC must fail.
  li a0, 70
  sw a0, 0(s0)
  li a5, 72
  INJECT_CONFIG a4, a5
  INJECT_TRIGGER INJECT_LR
  lr.w a1, (s0)
  INJECT_TRIGGER INJECT_SC_SUCCESS
  li a2, 71
  sc.w a3, a2, (s0)
  CHECK_EQ a3, 1
  lw a3, 0(s0)
  CHECK_EQ a3, 72

  PASS
  FAIL

.section .data, "aw"
.align 4
phantom_words: .space 32
