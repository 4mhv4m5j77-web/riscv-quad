// A sender holds the lock until its peer has counted the request.
.section .text.start, "ax"
.global _start
_start:
    csrr s0, mhartid
    li s1, 0xf0000300
    la s2, received
    slli s3, s0, 2
    add a0, s1, s3              // own msip
    add a1, s2, s3              // own count in RAM
    li s11, 0
    la t0, handler
    csrw mtvec, t0
    csrwi mie, 8                // MSIE only
    csrsi mstatus, 8
    li s4, 1                    // send to h+1, h+2, h+3 (mod 4)
    li s5, 1                    // swap value
    la s6, lock
    la s7, shared_counter
    la s8, attempted

next_peer:
    amoswap.w.aq t0, s5, (s6)
    // First owner waits until all three peers really tried the *held* lock.
    // Announce after the AMO, including on a failed first attempt.
    add t1, s8, s3
    sw s5, 0(t1)
    beqz t0, owner
retry:
    amoswap.w.aq t0, s5, (s6)
    bnez t0, retry
owner:
    mv t0, s8
    jal ra, wait_four
    lw t0, 0(s7)
    addi t0, t0, 1
    sw t0, 0(s7)
    add t0, s0, s4
    andi t0, t0, 3
    slli t0, t0, 2
    add t1, s1, t0
    add t2, s2, t0
    lw t3, 0(t2)
    addi t3, t3, 1              // only one sender owns the lock
    sw s5, 0(t1)
wait_ack:
    lw t4, 0(t2)
    bltu t4, t3, wait_ack
    bne t4, t3, fail
    amoswap.w.rl zero, zero, (s6)
    addi s4, s4, 1
    li t0, 4
    bltu s4, t0, next_peer

    la t0, done
    add t1, t0, s3
    sw s5, 0(t1)
    jal ra, wait_four           // stay interruptible while other harts finish
    li t1, 3
    bne s11, t1, fail
    lw t2, 0(a1)
    bne t2, t1, fail
    lw t2, 0(s7)
    li t1, 12
    bne t2, t1, fail
    li t0, 1
    j verdict

wait_four:                      // t0 points to four single-writer flags
    lw t1, 0(t0)
    lw t2, 4(t0)
    and t1, t1, t2
    lw t2, 8(t0)
    and t1, t1, t2
    lw t2, 12(t0)
    and t1, t1, t2
    beqz t1, wait_four
    ret

.balign 4
handler:
    sw zero, 0(a0)              // first instruction, before count or acknowledgment
    csrr a2, mcause
    li a3, 0x80000003
    bne a2, a3, fail
    addi s11, s11, 1
    sw s11, 0(a1)
    mret

fail:
    li t0, 2
verdict:
    li t1, 0xf0000108
    sw t0, 0(t1)
park:
    j park

.section .boot.data, "aw"
.balign 16
lock:           .word 0
shared_counter: .word 0
received:       .zero 16
attempted:      .zero 16
done:           .zero 16
