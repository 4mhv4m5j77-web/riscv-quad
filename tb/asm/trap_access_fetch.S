// Instruction access faults on invalid fetch addresses.
#include "common.inc"
#include "trap_common.inc"

.macro BAD_FETCH address
  li t1, \address
  li s0, 1
  mv s1, t1
  la s2, .Lresume\@
  jalr ra, 0(t1)
.Lresume\@:
.endm

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER
  BAD_FETCH 0x00010000 // unmapped gap
  BAD_FETCH 0xf0000000 // peripheral data is never executable

  // mret itself is legal; the subsequent fetch at mepc faults.
  li t1, 0x50000000
  csrw mepc, t1
  li s0, 1
  mv s1, t1
  la s2, after_bad_mret
  mret
after_bad_mret:

  // Execute the last boot-RAM word, then fault on sequential PC 0x4000.
  li s4, 0
  li s0, 1
  li s1, 0x00004000
  la s2, after_runoff
  li t1, 0x00003ffc
  jalr x0, 0(t1)
after_runoff:
  CHECK_EQ s4, 1

  PASS

  STANDARD_TRAP_HANDLER
  FAIL

.section .boot_top, "ax"
.align 2
top_of_boot:
  addi s4, s4, 1
