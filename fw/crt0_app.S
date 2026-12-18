# crt0_app.S - startup code for a four-core program sent through the UART loader.
#
# All four cores arrive here: core 0 by a call from the loader, cores 1 to 3 from the wait loop
# in crt0.S, possibly before core 0. Core 0 clears .bss and calls main. Cores 1 to 3 wait again, as
# in crt0.S, until main calls bthread_run.
#
# The stacks are the same 1 KiB per core at the top of boot RAM; the loader is done with them.
# mtvec still points at the panic handler in crt0.S.
    .section .init, "ax"
    .globl _astart
_astart:
    csrr a0, mhartid           # the loader leaves garbage in core 0's a0
    la   sp, __app_stack_top
    la   t1, __app_hart_stack_size
    mul  t1, t1, a0
    sub  sp, sp, t1
    bnez a0, _mt_park
    la   t0, _app_bss_start
    la   t1, _app_bss_end
1:
    bgeu t0, t1, 2f
    sw   zero, 0(t0)
    addi t0, t0, 4
    j    1b
2:
    call main
3:
    j    3b

# Cores 1 to 3, as in crt0.S. The loader starts core 0 only after these three have taken back its
# request, so the one they see here is bthread_run's.
_mt_park:
1:
    csrr t2, mip
    andi t2, t2, 8
    bnez t2, 2f
    wfi
    j    1b
2:
    lui  t1, 0xF0000
    slli t2, a0, 2
    add  t1, t1, t2
    sw   zero, 0x300(t1)
    la   t1, __boot_entry
    lw   t1, 0(t1)
    jr   t1                    # a0 = hart id
