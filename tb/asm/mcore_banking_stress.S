// Dirty and reread conflicting tags in all four banks.
#include "common.inc"
.option arch, +a

.section .text.start, "ax"
.global _start
_start:
  la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  la s0, bank_data
  csrr s4, mhartid
  slli s5, s4, 2
  add s0, s0, s5                // Each hart owns one word in every line.
  li s1, 2048                 // 32 KiB: four 8 KiB tag-conflict regions
  li s2, 0
  li s3, 0x31415927
  xor s3, s3, s4
.Lwrite:
  // Address increments by one line: addr[5:4] cycles through all four banks.
  sw s3, 0(s0)
  addi s0, s0, 16
  addi s2, s2, 1
  addi s3, s3, 0x25
  blt s2, s1, .Lwrite

  // Read every written line only after later tags have displaced the early
  // dirty lines. This checks refill data and all reconstructed evict addresses.
  la s0, bank_data
  add s0, s0, s5
  li s2, 0
  li s3, 0x31415927
  xor s3, s3, s4
.Lreadback:
  lw t0, 0(s0)
  bne t0, s3, _fail
  addi s0, s0, 16
  addi s2, s2, 1
  addi s3, s3, 0x25
  blt s2, s1, .Lreadback
  PASS
  FAIL

.section .bss.ddr, "aw", @nobits
.align 13
bank_data: .space 32768
