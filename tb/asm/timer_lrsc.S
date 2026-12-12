// Each core interrupts its own LR/SC sequence. The handler leaves an LR on the same word.
#include "mcore4_common.inc"
.section .text.start,"ax"
.global _start
_start:
    csrr a0, mhartid
    li s0, 0xf0000200
    slli t0, a0, 3
    add s0, s0, t0
    li s1, 0xf0000280
    li s2, 0xf0000300
    slli t0, a0, 2
    add s2, s2, t0
    la s3, count
    la t0, handler
    csrw mtvec, t0
    li t0, 128
    csrw mie, t0
    li s4, 0
    li s5, 12
again:
    // Mix peripheral reads and writes with the other cores' alarms and increments.
    li t0, 0xf0000100
    lw t1, 0(t0)
    QCHECK t1, 4
    sw s5, 0(s2)
    lw t0, 0(s2)
    andi t1, s5, 1
    bne t0, t1, _fail
    sw zero, 0(s2)
    lw t0, 0(s1)
    addi t0, t0, 250
    sw t0, 0(s0)
    sw zero, 4(s0)
    lr.w t2, (s3)
    csrsi mstatus, 8
wait:
    beqz s4, wait
    QCHECK s4, 1
    sc.w t0, t2, (s3)
    beqz t0, _fail
    csrci mstatus, 8
    li s4, 0
retry:
    lr.w t0, (s3)
    addi t0, t0, 1
    sc.w t1, t0, (s3)
    bnez t1, retry
    addi s5, s5, -1
    bnez s5, again
    la t0, finished
    li t1, 1
    amoadd.w zero, t1, (t0)
1:  lw t1, 0(t0)
    li t2, 4
    bne t1, t2, 1b
    lw t0, 0(s3)
    QCHECK t0, 48
    MCORE4_FINISH
handler:
    csrr a1, mcause
    li a2, 0x80000007
    bne a1, a2, _fail
    li a1, -1
    sw a1, 4(s0)
    addi s4, s4, 1
    lr.w a1, (s3)
    mret
_fail: MCORE4_FAIL
.section .data,"aw"
.balign 16
count: .word 0
finished: .word 0
MCORE4_SHARED_BSS
