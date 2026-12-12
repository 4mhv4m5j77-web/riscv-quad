// The addresses share one two-way cache set. The third store forces a writeback.
.section .text.start, "ax"
.globl _start
_start:
    csrr t0, mhartid
    bnez t0, park
    la s0, addresses
    li s1, 4
write:
    lw t0, 0(s0)
    sw t0, 0(t0)
    addi s0, s0, 4
    addi s1, s1, -1
    bnez s1, write

    la s0, addresses
    li s1, 4
read:
    lw t0, 0(s0)
    lw t1, 0(t0)
    bne t0, t1, fail
    addi s0, s0, 4
    addi s1, s1, -1
    bnez s1, read

    li t1, PASS_CODE
    j done
fail:
    li t1, 37
done:
    li t0, 0xf0000108
    sw t1, 0(t0)
park:
    j park

.section .rodata
.balign 4
addresses:
    .word 0x401ffffc, 0x403ffffc, 0x40fffffc, LAST_WORD
