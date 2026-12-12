// Writes to the test port set the three input pins or arm a timed change.
#include "common.inc"
.section .text.start,"ax"
.global _start
_start:
    li s0, 0xf0000f40
    la s1, word
    la t0, handler
    csrw mtvec, t0
    li s2, 0
    li s3, 0
    li s4, 0
    li s5, 0x888
    li s6, 0
    li s8, 0
    csrw mie, s5

    // Read every combination with global MIE clear, then enable it while still pending.
    .irp mask,8,128,2048,136,2056,2176,2184
      li t1, \mask
      sw t1, 0(s0)
      csrr t2, mip
      bne t1, t2, _fail
      csrsi mstatus, 8
      addi s3, s3, 1
      csrci mstatus, 8
      bne s2, s3, _fail
    .endr

    // Each source stays visible while its own enable is clear.
    csrsi mstatus, 8
    .irp mask,8,128,2048
      li t1, \mask
      csrc mie, t1
      sw t1, 0(s0)
      csrr t2, mip
      bne t1, t2, _fail
      sw zero, 0(s0)
      csrs mie, t1
    .endr
    bne s2, s3, _fail

    // A pulse behind a load or division must leave the following instruction runnable once.
    li t0, 1
    sw t0, 0(s0)
    lw a0, 0(s1)
    addi s4, s4, 1
    li t0, 2
    sw t0, 0(s0)
    div a0, s5, t0
    addi s4, s4, 1
    CHECK_EQ s4, 2
    bne s2, s3, _fail

    // A timer starts the drain and an external request overtakes it.
    li t0, 3
    sw t0, 0(s0)
    lw a0, 0(s1)
    addi s3, s3, 1
    bne s2, s3, _fail
    li t0, 0x8000000b
    bne a3, t0, _fail

    // The handler uses SC on the interrupted reservation, then leaves a new LR for mret.
    li s6, 1
    li t0, 4
    sw t0, 0(s0)
    lr.w a0, (s1)
    sc.w a0, s5, (s1)
    CHECK_EQ a0, 1
    li s6, 0

    // Keep MSIP high until the second entry. Both entries must save the same PC.
    la s7, resumed
    li t0, 5
    sw t0, 0(s0)
resumed:
    addi s4, s4, 1
    CHECK_EQ s4, 3
    CHECK_EQ s2, 11

    // Temporarily replace the interrupt vector. The inner ecall returns to the outer handler.
    li s6, 2
    li t0, 8
    sw t0, 0(s0)
    CHECK_EQ s2, 12
    CHECK_EQ s8, 1
    csrci mstatus, 8
    li t0, 6
    sw t0, 0(s0)
    csrr a0, mip
    csrr a1, mip
    csrr a2, mip
    csrr a3, mip
    CHECK_EQ a0, 0
    CHECK_EQ a1, 0x880
    CHECK_EQ a2, 0x880
    CHECK_EQ a3, 8
    PASS
handler:
    addi s2, s2, 1
    csrr a3, mcause
    li a4, 1
    beq s6, a4, reserved
    li a4, 2
    beq s6, a4, nested
    li a4, 10
    blt s2, a4, 1f
    csrr a4, mepc
    bne a4, s7, _fail
1:  mret
reserved:
    sc.w a1, zero, (s1)
    bnez a1, _fail
    lr.w a1, (s1)
    mret
nested:
    csrr a5, mepc
    csrr a6, mstatus
    la a4, inner
    csrw mtvec, a4
    ecall
    csrw mepc, a5
    csrw mstatus, a6
    mret
inner:
    csrr a4, mcause
    li a7, 11
    bne a4, a7, _fail
    addi s8, s8, 1
    csrr a4, mepc
    addi a4, a4, 4
    csrw mepc, a4
    mret
    FAIL
.section .data,"aw"
.balign 16
word: .word 19
