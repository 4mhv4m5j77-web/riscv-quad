// With the handler outside memory, ecall must lead to an instruction access fault.
.section .text.start, "ax"
.globl _start
_start:
    li t0, 0x50000000
    csrw mtvec, t0
    ecall
