# Read calibration status from boot RAM, then store and reload a word in DDR.
#include "common.inc"
.section .text.start, "ax"
.globl _start
_start:
    li t0, 0xf0000184
    lw t1, 0(t0)
    bnez t1, _fail
1:  lw t1, 0(t0)
    beqz t1, 1b
    CHECK_EQ t1, 1
    li t0, 0x40000100
    li t1, 0xa1b2c3d4
    sw t1, 0(t0)
    lw t2, 0(t0)
    bne t1, t2, _fail
    # An idle UART has room to transmit and no byte to read.
    li t0, 0xf0000004
    lw t1, 0(t0)
    CHECK_EQ t1, 6
    PASS
    FAIL
