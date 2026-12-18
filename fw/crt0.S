# crt0.S - reset entry and trap handler, in boot RAM at address 0.
#
# All four cores start here. Each one sets its trap handler and takes a 1 KiB stack at the top
# of boot RAM. Core 0 then clears .bss and calls main. Cores 1 to 3 wait in _park until core 0
# sends them a software interrupt, then jump to the address in __boot_entry with their hart id
# in a0. Interrupts are off all the while: they only look at the request.
#
# A trap prints "PANIC: trap" on the UART and stops the core that took it.

    .section .init, "ax"
    .globl _start
_start:
    la   t0, _trap_handler
    csrw mtvec, t0
    csrr a0, mhartid
    la   sp, _stack_top
    la   t1, __hart_stack_size # a linker symbol: its address is the size in bytes
    mul  t1, t1, a0
    sub  sp, sp, t1
    bnez a0, _park
    la   t0, _bss_start
    la   t1, _bss_end
1:
    bgeu t0, t1, 2f
    sw   zero, 0(t0)
    addi t0, t0, 4
    j    1b
2:
    call main
3:
    j    3b

# Cores 1 to 3 wait here. This loop uses no memory, and a reset clears the request in hardware, so
# nothing an earlier program left behind can start a core. Core 0 writes __boot_entry first.
_park:
1:
    csrr t2, mip
    andi t2, t2, 8             # MSIP: the software interrupt request
    bnez t2, 2f
    wfi                        # a no-op on this chip
    j    1b
2:
    lui  t1, 0xF0000
    slli t2, a0, 2
    add  t1, t1, t2
    sw   zero, 0x300(t1)       # take it back, so that core 0 can see that we have it
    la   t1, __boot_entry
    lw   t1, 0(t1)
    jr   t1                    # a0 = hart id
    .balign 4
_trap_handler:
    lui  t0, 0xF0000           # UART
    la   t1, _panic_msg
1:
    lbu  t2, 0(t1)
    beqz t2, 3f
2:
    lw   t3, 4(t0)
    andi t3, t3, 1             # status bit 0: transmit FIFO full
    bnez t3, 2b
    sw   t2, 0(t0)
    addi t1, t1, 1
    j    1b
3:
    j    3b

    .section .rodata
_panic_msg:
    .asciz "\nPANIC: trap\n"
