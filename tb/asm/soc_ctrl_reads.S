// Read control registers, counter increments and unassigned words.
#include "common.inc"
.option arch, +a
.option norvc

.section .text.start, "ax"
.global _start
_start:
  li t0, 0xf0000100

  lw t1, 0x00(t0)           // VERSION
  CHECK_EQ t1, 4
  lw t1, 0x04(t0)           // NUM_CORES
  CHECK_EQ t1, 1

// Read CORE0_COMMIT twice with several instructions between the reads. It must increase.
  lw s0, 0x10(t0)
  addi s1, s0, 0
  xori s1, s1, 0x55
  xori s1, s1, 0x55
  addi s1, s1, 0
  lw s2, 0x10(t0)
  bgeu s0, s2, _fail

// Unused control registers read as zero.
  lw t1, 0x0c(t0)           // reserved
  bnez t1, _fail
  lw t1, 0x40(t0)           // unused
  bnez t1, _fail
  lw t1, 0xfc(t0)           // unmapped ctrl offset
  bnez t1, _fail

// DDR calibration can rise once. The block RAM build always reads zero.
  lw s0, 0x84(t0)
  sltiu t2, s0, 2
  beqz t2, _fail
  addi s1, s0, 0
  xori s1, s1, 1
  xori s1, s1, 1
  lw s2, 0x84(t0)
  sltiu t2, s2, 2
  beqz t2, _fail
  bltu s2, s0, _fail

// The UART shim reads zero at both allocated and unallocated offsets.
  li t0, 0xf0000000
  lw t1, 0x08(t0)           // UART interrupt enable
  bnez t1, _fail
  lw t1, 0x04(t0)           // UART_STAT
  bnez t1, _fail

  PASS
  FAIL
