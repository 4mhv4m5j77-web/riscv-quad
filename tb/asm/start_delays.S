// Two handoffs use different entry words, as the loader and the program do.
// DELAY_HART and DELAY_AT select one slow participant and one point in both handoffs.
#include "mcore4_common.inc"
.macro delay point
.if DELAY_AT == \point
    li t2, DELAY_HART
    bne a0, t2, 2f
    li t2, 1000
1:  addi t2, t2, -1
    bnez t2, 1b
2:
.endif
.endm
.section .text.start,"ax"
.global _start
_start:
    csrr a0, mhartid
    slli t0, a0, 2
    li s0, 0xf0000300
    add s1, s0, t0
    la s2, entries
    li s3, 0
    bnez a0, park
owner:
    delay 0
    la t0, again
    beqz s3, 1f
    la t0, worker
1:  sw t0, 0(s2)
    li t0, 1
    sw t0, 4(s0)
    sw t0, 8(s0)
    sw t0, 12(s0)
    delay 1
wait_clear:
    lw t0, 4(s0)
    lw t1, 8(s0)
    or t0, t0, t1
    lw t1, 12(s0)
    or t0, t0, t1
    bnez t0, wait_clear
    delay 2
    lw t0, 0(s2)
    jr t0
park:
    delay 0
1:  csrr t0, mip
    andi t0, t0, 8
    beqz t0, 1b
    delay 1
    sw zero, 0(s1)
    delay 2
    lw t0, 0(s2)
    jr t0
again:
    bnez s3, _fail
    addi s3, s3, 1
    addi s2, s2, 4
    beqz a0, owner
    j park
worker:
    QCHECK s3, 1
    lw t0, 0(s1)
    bnez t0, _fail
    MCORE4_FINISH
_fail: MCORE4_FAIL
.section .boot.data,"aw"
entries: .zero 8
MCORE4_SHARED_BSS
