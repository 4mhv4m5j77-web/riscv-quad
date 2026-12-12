# Only hart 0 reads the UART. Change each letter's case so tty echo cannot pass the test.
.section .text
    j .       # The ELF entry is past the start of this section.
.globl _start
_start:
    csrr t0, mhartid
    bnez t0, park
    li t0, 0xf0000000
    li t1, '>'
    sw t1, 0(t0)
read:
    lw t1, 4(t0)
    andi t1, t1, 2
    bnez t1, read
    lw t1, 0(t0)
    xori t1, t1, 32
write:
    lw t2, 4(t0)
    andi t2, t2, 1
    bnez t2, write
    sw t1, 0(t0)
    j read
park:
    j park
