// Misaligned loads and stores trap without changing memory.
#include "common.inc"
#include "trap_common.inc"

.macro BAD_LOAD op, offset
  li a0, 0x5a5aa5a5
  li s0, 4
  la s1, .Lfault\@
  la s2, .Lresume\@
.Lfault\@:
  \op a0, \offset(s4)
.Lresume\@:
  CHECK_EQ a0, 0x5a5aa5a5
.endm

.macro BAD_STORE op, offset
  li a1, 0xcafebabe
  li s0, 6
  la s1, .Lfault\@
  la s2, .Lresume\@
.Lfault\@:
  \op a1, \offset(s4)
.Lresume\@:
  lw a0, 0(s4)
  CHECK_EQ a0, 0x44332211
  lw a0, 4(s4)
  CHECK_EQ a0, 0x88776655
.endm

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER
  la s4, neighbors

  BAD_LOAD lh, 1
  BAD_LOAD lhu, 1
  BAD_LOAD lw, 1
  BAD_LOAD lw, 2
  BAD_LOAD lw, 3
  BAD_STORE sh, 1
  BAD_STORE sw, 2

  PASS
  STANDARD_TRAP_HANDLER
  FAIL

.section .data, "aw"
.align 2
neighbors: .word 0x44332211, 0x88776655
