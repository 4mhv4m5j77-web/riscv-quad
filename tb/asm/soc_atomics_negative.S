// Atomic access faults and a successful SC after a cache eviction.
#include "common.inc"
#include "trap_common.inc"

.macro VERIFY_PRESERVED
  CHECK_EQ a0, 0x5a5aa5a5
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
  la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  INSTALL_TRAP_HANDLER
  la s4, atomic_target
  li t0, 0x11223344
  sw t0, 0(s4)
  li s5, 0xf0000200
  addi s6, s4, 1

  BAD_LR s5, 5
  BAD_SC s5, 7
  BAD_AMO s5, 7
  BAD_LR s6, 4
  BAD_SC s6, 6
  BAD_AMO s6, 6

// Lines 0x800 bytes apart share a set in both test caches. Evict the LR line
// with three fills and check that SC can still use its reservation.
  li t0, 0x11223344
  sw t0, 0(s4)
  lr.w t1, (s4)
  CHECK_EQ t1, 0x11223344
  li t0, 0x800
  add t0, s4, t0
  lw t2, 0(t0)
  li t0, 0x1000
  add t0, s4, t0
  lw t2, 0(t0)
  li t0, 0x1800
  add t0, s4, t0
  lw t2, 0(t0)
  li t3, 0xdecafbad
  sc.w t4, t3, (s4)
  CHECK_EQ t4, 0
  lw t4, 0(s4)
  CHECK_EQ t4, 0xdecafbad
  PASS
  STANDARD_TRAP_HANDLER 0, VERIFY_PRESERVED
  FAIL

.section .data.ddr, "aw"
.align 11
atomic_target: .word 0, 0, 0, 0
  .space 0x7f0
conflict_1: .word 1
  .space 0x7fc
conflict_2: .word 2
  .space 0x7fc
conflict_3: .word 3
