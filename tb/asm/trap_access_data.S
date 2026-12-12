// Access faults on invalid data addresses.
#include "common.inc"
#include "trap_common.inc"

.macro ACCESS_PAIR address
  li s4, \address
  li a0, 0x5a5aa5a5
  li s0, 5
  la s1, .Lload\@
  la s2, .Lafterload\@
.Lload\@:
  lw a0, 0(s4)
.Lafterload\@:
  CHECK_EQ a0, 0x5a5aa5a5

  li s0, 7
  la s1, .Lstore\@
  la s2, .Lafterstore\@
  li a1, 0x12345678
.Lstore\@:
  sw a1, 0(s4)
.Lafterstore\@:
.endm

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER
  ACCESS_PAIR 0x00010000 // between boot RAM and DDR3
  ACCESS_PAIR 0x50000000 // immediately above the DDR3 window
  ACCESS_PAIR 0xeffff000 // below the peripheral page

  // Reserved peripheral offsets are legal data accesses and read as zero.
  li s4, 0xf0000400
  lw a0, 0(s4)
  CHECK_EQ a0, 0
  li a1, 0xdeadbeef
  sw a1, 0(s4)
  lw a0, 0(s4)
  CHECK_EQ a0, 0
  PASS

  STANDARD_TRAP_HANDLER
  FAIL
