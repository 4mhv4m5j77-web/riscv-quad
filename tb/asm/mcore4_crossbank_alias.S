// Have each hart read and write different tags and sets in every bank.
#include "mcore4_common.inc"

.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  la s0, alias_area
  slli s1, a0, 6                 // independent index bits per hart
  add s0, s0, s1
  li s2, 0                       // tag region
tag_write:
  li s3, 0                       // bank
bank_write:
  slli t0, s2, 13
  add t0, s0, t0
  slli t1, s3, 4
  add t0, t0, t1
  slli t2, a0, 24
  slli t3, s2, 12
  or t2, t2, t3
  slli t3, s3, 8
  or t2, t2, t3
  ori t2, t2, 0x5a
  sw t2, 0(t0)
  addi s3, s3, 1
  li t4, 4
  blt s3, t4, bank_write
  addi s2, s2, 1
  blt s2, t4, tag_write

  // Four tags in a 2-way set force dirty evictions; every value is refilled.
  li s2, 0
tag_read:
  li s3, 0
bank_read:
  slli t0, s2, 13
  add t0, s0, t0
  slli t1, s3, 4
  add t0, t0, t1
  lw t2, 0(t0)
  slli t3, a0, 24
  slli t4, s2, 12
  or t3, t3, t4
  slli t4, s3, 8
  or t3, t3, t4
  ori t3, t3, 0x5a
  bne t2, t3, _fail
  addi s3, s3, 1
  li t4, 4
  blt s3, t4, bank_read
  addi s2, s2, 1
  blt s2, t4, tag_read
  MCORE4_FINISH
_fail: MCORE4_FAIL

.section .bss.ddr, "aw", @nobits
.align 13
alias_area: .space 0x6200
MCORE4_SHARED_BSS
