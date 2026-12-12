// First and last mapped words of the device and DDR windows.
#include "common.inc"
.option arch, +a
.option norvc

.section .text.start, "ax"
.global _start
_start:
  li t0, 0xf0000000
  lw t1, 0(t0)              // UART-window first word: TX shim
  bnez t1, _fail
  lw t1, 0xfc(t0)           // UART-window last word
  bnez t1, _fail

  li t0, 0xf0000100
  sw zero, 0(t0)            // ctrl first word: read-only VERSION (ignored)
  lw t1, 0xfc(t0)           // ctrl last word: unallocated
  bnez t1, _fail

  // Writes to the old cache counters, watchdog and crash words all read back zero.
  addi t2, t0, 0x20
  addi t3, t0, 0x80
1:
  sw t2, 0(t2)
  lw t1, 0(t2)
  bnez t1, _fail
  addi t2, t2, 4
  bne t2, t3, 1b

  // Each core reads its two alarm halves and its own software request at reset.
  csrr a0, mhartid
  li t0, 0xf0000200
  slli t1, a0, 3
  add t0, t0, t1
  lw t1, 0(t0)
  lw t2, 4(t0)
  li t3, -1
  bne t1, t3, _fail
  bne t2, t3, _fail
  li t0, 0xf0000300
  slli t1, a0, 2
  add t0, t0, t1
  lw t1, 0(t0)
  bnez t1, _fail

  li t0, 0xf0000400
  lw t1, 0(t0)              // shim first word
  bnez t1, _fail
  li t0, 0xf0000ffc
  lw t1, 0(t0)              // shim/periph last word
  bnez t1, _fail

  li t0, 0x40000000
  li t2, 0x13579bdf
  sw t2, 0(t0)              // DDR-window first word
  lw t1, 0(t0)
  bne t1, t2, _fail
  li t0, 0x4003fffc
  li t2, 0x2468ace0
  sw t2, 0(t0)              // DDR-window last word (DDR_LINES=16384)
  lw t1, 0(t0)
  bne t1, t2, _fail

  PASS
  FAIL
