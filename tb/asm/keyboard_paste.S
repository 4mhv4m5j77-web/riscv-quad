// Hart 0 measures RX-ready in the spacing case and leaves DATA unread in the buffer case.
.section .text.start, "ax"
.globl _start
_start:
    csrr t0, mhartid
    bnez t0, park
    li s0, 0xf0000000
    li t0, 1
    sw t0, 8(s0)          // Only the receive FIFO can raise the external interrupt.
    li s1, 0x800          // mip.MEIP
    li t0, '>'
    sw t0, 0(s0)
mode:
    csrr t0, mip
    bltu t0, s1, mode
    lw t0, 0(s0)
    li t1, 'B'
    beq t0, t1, buffer

    li s2, 16
    li s3, 0
    li s4, -1
spacing:
    addi t4, s3, -4       // Zero gap if the next byte is already waiting.
poll:
    csrr t1, mcycle
    csrr a1, mip
    mv t3, t4
    csrr t4, mcycle
    csrr a2, mip
    bltu a2, s1, poll
    csrr t5, mcycle
    // Keep the clock just before the last empty poll and two instructions after the first ready one.
    bgeu a1, s1, arrived
    mv t3, t1
    mv t4, t5
arrived:
    lw a0, 0(s0)
    sw a0, 0(s0)
    beqz s3, next
    // Single issue: the last empty poll was at or after t3+1, so arrival was at least t3+2.
    // The previous ready poll was at or before s3-2. Keep the smallest lower bound.
    sub t0, t3, s3
    addi t0, t0, 4
    bgeu t0, s4, next
    mv s4, t0
next:
    mv s3, t4
    addi s2, s2, -1
    bnez s2, spacing
    li t1, 4
minimum:
    sw s4, 0(s0)
    srli s4, s4, 8
    addi t1, t1, -1
    bnez t1, minimum
    j done

buffer:
    csrr t0, mcycle
    li t1, 1600000        // Time for the whole 256-byte paste before the first read.
    add t1, t1, t0
hold:
    csrr t0, mcycle
    bltu t0, t1, hold
drain:
    lw t0, 4(s0)
    andi t0, t0, 2
    bnez t0, done
    lw a0, 0(s0)
tx:
    lw t0, 4(s0)
    andi t0, t0, 1
    bnez t0, tx
    sw a0, 0(s0)
    j drain

done:
    sw zero, 0x108(s0)
park:
    j park
