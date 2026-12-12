// Subword accesses, byte enables and load dependencies.
#include "common.inc"

.section .text.start, "ax"
.global _start
_start:
  la s0, load_bytes
  lb s1, 0(s0)
  CHECK_EQ s1, 1
  lbu s1, 0(s0)
  CHECK_EQ s1, 1
  lb s1, 1(s0)
  CHECK_EQ s1, 127
  lbu s1, 1(s0)
  CHECK_EQ s1, 127
  lb s1, 2(s0)
  CHECK_EQ s1, -1
  lbu s1, 2(s0)
  CHECK_EQ s1, 255
  lb s1, 3(s0)
  CHECK_EQ s1, -128
  lbu s1, 3(s0)
  CHECK_EQ s1, 128

  la s0, load_halves
  lh s1, 0(s0)
  CHECK_EQ s1, 32767
  lhu s1, 0(s0)
  CHECK_EQ s1, 32767
  lh s1, 2(s0)
  CHECK_EQ s1, -32767
  lhu s1, 2(s0)
  CHECK_EQ s1, 32769
  lw s1, 0(s0)
  CHECK_EQ s1, 0x80017fff

  // Each strobe shape is checked against untouched neighboring lanes.
  la s0, work
  li s2, 0x11223344
  sw s2, 0(s0)
  li s2, 0xaa
  sb s2, 0(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0x112233aa

  li s2, 0x11223344
  sw s2, 0(s0)
  li s2, 0xbb
  sb s2, 1(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0x1122bb44

  li s2, 0x11223344
  sw s2, 0(s0)
  li s2, 0xcc
  sb s2, 2(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0x11cc3344

  li s2, 0x11223344
  sw s2, 0(s0)
  li s2, 0xdd
  sb s2, 3(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0xdd223344

  li s2, 0x11223344
  sw s2, 0(s0)
  li s2, 0xbeef
  sh s2, 0(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0x1122beef

  li s2, 0x11223344
  sw s2, 0(s0)
  li s2, 0xbeef
  sh s2, 2(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0xbeef3344

  li s2, 0xa5a55a5a
  sw s2, 0(s0)
  lw s1, 0(s0)
  CHECK_EQ s1, 0xa5a55a5a

  // Store-to-load, load-use, and read-modify-write checks.
  li s2, 0x80
  sb s2, 4(s0)
  lb s1, 4(s0)
  CHECK_EQ s1, -128
  lbu s1, 4(s0)
  CHECK_EQ s1, 128
  li s2, 0x8001
  sh s2, 6(s0)
  lh s1, 6(s0)
  CHECK_EQ s1, -32767
  lhu s1, 6(s0)
  CHECK_EQ s1, 32769
  li s2, 0xcafebabe
  sw s2, 8(s0)
  lw s1, 8(s0)
  CHECK_EQ s1, 0xcafebabe

  li s2, 0x01020304
  sw s2, 12(s0)
  lbu s1, 13(s0)
  addi s1, s1, 1
  sb s1, 13(s0)
  lw s1, 12(s0)
  CHECK_EQ s1, 0x01020404

  PASS
  FAIL

.section .rodata, "a"
.align 2
load_bytes:  .word 0x80ff7f01
load_halves: .word 0x80017fff

.section .data, "aw"
.align 4
work: .space 32
