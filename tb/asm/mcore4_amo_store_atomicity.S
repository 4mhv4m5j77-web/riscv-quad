// Race an atomic swap against a store after testing each order separately.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  beqz a0, h0
  li t0, 1
  beq a0, t0, h1
  j observer
h0:
  la s0, atom
  la s1, phase
  li t0, 0x11111111
  sw t0, 0(s0)
  li t1, 0xaaaaaaaa
  amoswap.w t2, t1, (s0)          // AMO before store
  QCHECK t2, 0x11111111
  li t0, 1
  sw t0, 0(s1)
1: lw t0, 0(s1)
  li t1, 2
  bne t0, t1, 1b
  lw t2, 0(s0)
  QCHECK t2, 0x55555555

  li t0, 3
  sw t0, 0(s1)                    // request store-before-AMO
2: lw t0, 0(s1)
  li t1, 4
  bne t0, t1, 2b
  li t1, 0xcccccccc
  amoswap.w t2, t1, (s0)
  QCHECK t2, 0x77777777
  lw t2, 0(s0)
  QCHECK t2, 0xcccccccc

  li t0, 0x22222222
  sw t0, 0(s0)
  li t0, 5
  sw t0, 0(s1)                    // simultaneous race
  li t1, 0xdddddddd
  amoswap.w s2, t1, (s0)
3: lw t0, 0(s1)
  li t1, 6
  bne t0, t1, 3b
  lw s3, 0(s0)
  li t0, 0x22222222
  bne s2, t0, 4f
  li t0, 0x99999999
  bne s3, t0, _fail              // AMO then store
  j 5f
4: li t0, 0x99999999
  bne s2, t0, _fail
  li t0, 0xdddddddd
  bne s3, t0, _fail              // store then AMO
5: li t0, 7
  sw t0, 0(s1)
  j finish
h1:
  la s0, atom
  la s1, phase
1: lw t0, 0(s1)
  li t1, 1
  bne t0, t1, 1b
  li t2, 0x55555555
  sw t2, 0(s0)
  li t0, 2
  sw t0, 0(s1)
2: lw t0, 0(s1)
  li t1, 3
  bne t0, t1, 2b
  li t2, 0x77777777
  sw t2, 0(s0)
  li t0, 4
  sw t0, 0(s1)
3: lw t0, 0(s1)
  li t1, 5
  bne t0, t1, 3b
  li t2, 0x99999999
  sw t2, 0(s0)
  li t0, 6
  sw t0, 0(s1)
4: lw t0, 0(s1)
  li t1, 7
  bne t0, t1, 4b
  j finish
observer:
  la t0, phase
1: lw t1, 0(t0)
  li t2, 7
  bne t1, t2, 1b
finish: MCORE4_FINISH
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 6
atom: .word 0
phase: .word 0
MCORE4_SHARED_BSS
