// A delayed load keeps a branch in flight while the real instruction cache replies.
.option norvc
.section .text
.global _start
_start:
    lui t0, 0x40000
    lw t1, 0(t0)
    beq t1, zero, target
    sw t0, 4(t0)
    csrrw zero, mscratch, t0
    amoadd.w t2, t0, (t0)
    addi t3, zero, -1
.org 64
target:
    addi t3, zero, 123
    addi t4, t3, 1
1:  j 1b
