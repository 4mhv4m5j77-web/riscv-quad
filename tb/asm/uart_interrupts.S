// Three peers poll mip with MEIE masked. Core zero reads the bytes and sends them back.
#include "mcore4_common.inc"
.section .text.start,"ax"
.global _start
_start:
    csrr a0, mhartid
    li s0, 0xf0000000
    la t0, handler
    csrw mtvec, t0
    bnez a0, peer
    li t0, 1
    sw t0, 8(s0)
    sw t0, 0x180(s0)
    sw t0, 0x300(s0)
    sw zero, 0x200(s0)
    sw zero, 0x204(s0)
    la s1, expected
    li s2, 0
    la t0, seen
1:  lw t1, 0(t0)
    li t2, 3
    bne t1, t2, 1b
    // Three 160-clock frames must be complete before allowing entry.
    csrr t0, mcycle
    li t2, 600
2:  csrr t1, mcycle
    sub t1, t1, t0
    bltu t1, t2, 2b
    li t0, 0x888
    csrw mie, t0
    csrsi mstatus, 8
    li t0, 5
3:  bne s2, t0, 3b
    j finish
peer:
    csrsi mstatus, 8
    li t2, 0x800
1:  csrr t0, mip
    and t0, t0, t2
    beqz t0, 1b
    la t0, seen
    li t1, 1
    amoadd.w zero, t1, (t0)
finish:
    MCORE4_FINISH
handler:
    bnez a0, _fail
    csrr a1, mcause
    li a2, 3
    beq s2, a2, software
    li a2, 4
    beq s2, a2, timer
    li a2, 0x8000000b
    bne a1, a2, _fail
    lw a1, 0(s0)
    add a2, s1, s2
    lbu a2, 0(a2)
    bne a1, a2, _fail
    li a2, 2
    bne s2, a2, counted
    lw a2, 12(s0)
    QCHECK a2, 2
    lbu a2, 0(s1)
    sw a2, 0(s0)
    lbu a2, 1(s1)
    sw a2, 0(s0)
    sw a1, 0(s0)
    j counted
software:
    li a2, 0x80000003
    bne a1, a2, _fail
    sw zero, 0x300(s0)
    j counted
timer:
    li a2, 0x80000007
    bne a1, a2, _fail
    li a2, -1
    sw a2, 0x204(s0)
counted:
    addi s2, s2, 1
    mret
_fail: MCORE4_FAIL
.section .boot.data,"aw"
expected: .ascii "rV!"
.balign 4
seen: .word 0
MCORE4_SHARED_BSS
