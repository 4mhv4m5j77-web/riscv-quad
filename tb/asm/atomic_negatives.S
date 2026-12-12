// Faulting atomics preserve the destination and reservation.
#include "common.inc"
#include "trap_common.inc"

// Every case starts with a valid reservation on s4.  Inside the handler, a
// successful SC to s4 proves the fault neither changed nor consumed it.
.macro VERIFY_PRESERVED
  CHECK_EQ a0, 0x5a5aa5a5
  lw t1, 0(s4)
  CHECK_EQ t1, 0x11223344
  lw t1, 4(s4)
  CHECK_EQ t1, 0x55667788
  li a1, 0xa5a55a5a
  sc.w t1, a1, (s4)
  CHECK_EQ t1, 0
  lw t1, 0(s4)
  CHECK_EQ t1, 0xa5a55a5a
  li t1, 0x11223344
  sw t1, 0(s4)
  lr.w t1, (s4)             // mret must cancel this reservation
.endm

.macro ARM
  lr.w t0, (s4)
  CHECK_EQ t0, 0x11223344
.endm

.macro BAD_LR addrreg, cause
  ARM
  li a0, 0x5a5aa5a5
  li s0, \cause
  la s1, .Lfault\@
  la s2, .Lresume\@
.Lfault\@:
  lr.w a0, (\addrreg)
.Lresume\@:
  sc.w t1, a1, (s4)
  CHECK_EQ t1, 1
.endm

.macro BAD_SC addrreg, cause
  ARM
  li a0, 0x5a5aa5a5
  li a1, 0xcafebabe
  li s0, \cause
  la s1, .Lfault\@
  la s2, .Lresume\@
.Lfault\@:
  sc.w a0, a1, (\addrreg)
.Lresume\@:
  sc.w t1, a1, (s4)
  CHECK_EQ t1, 1
.endm

.macro BAD_AMO addrreg, cause
  ARM
  li a0, 0x5a5aa5a5
  li a1, 0xcafebabe
  li s0, \cause
  la s1, .Lfault\@
  la s2, .Lresume\@
.Lfault\@:
  amoadd.w.aqrl a0, a1, (\addrreg)
.Lresume\@:
  sc.w t1, a1, (s4)
  CHECK_EQ t1, 1
.endm

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER
  la s4, atomic_neighbors
  li s5, 0xf0000200       // legal normal-data periph, illegal for atomics
  addi s6, s4, 1          // misaligned mapped word
  li s7, 0x20000000       // unmapped hole

  BAD_LR s5, 5
  BAD_SC s5, 7
  BAD_AMO s5, 7

  BAD_LR s6, 4
  BAD_SC s6, 6
  BAD_AMO s6, 6

  BAD_AMO s7, 7

  // A core-resolved SC has rd=1 and performs no write/no dmem transaction.
  li t0, 0x11223344
  sw t0, 0(s4)
  li a1, 0xdeadbeef
  sc.w a0, a1, (s4)
  CHECK_EQ a0, 1
  lw t0, 0(s4)
  CHECK_EQ t0, 0x11223344

  PASS
  STANDARD_TRAP_HANDLER 0, VERIFY_PRESERVED
  FAIL

.section .data, "aw"
.align 4
atomic_neighbors: .word 0x11223344, 0x55667788
