// Issue a cached load on the edge that completes a device read.
#include "mcore4_common.inc"
.section .text.start,"ax"
.global _start
_start:
  la t0,ddr_entry
  jr t0
.section .text.ddr,"ax"
ddr_entry:
  MCORE4_RELEASE
  li s0,0xf0000120
  la s1,boot_go
  li s2,64
  .balign 16
handoff_first:
  lw t2,0(s0)
  lw t3,0(s1)
  addi s2,s2,-1
  bnez s2,handoff_first
  MCORE4_FINISH
_fail:
  MCORE4_FAIL
MCORE4_SHARED_BSS
