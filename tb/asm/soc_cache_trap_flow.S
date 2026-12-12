// Trap from DDR code to a handler in boot RAM and resume.
#include "common.inc"
.option arch, +zicsr

.section .text.start, "ax"
.global _start
_start:
  la t0, boot_trap_handler
  csrw mtvec, t0
  la t0, ddr_entry
  jr t0

.section .boot.trap, "ax"
.align 2
boot_trap_handler:
  csrr t0, mcause
  bne t0, s0, boot_fail
  csrr t0, mepc
  bne t0, s1, boot_fail
  csrr t1, mtval
  bnez t1, boot_fail
  addi t0, t0, 4
  csrw mepc, t0
  addi s2, s2, 1
  mret
boot_fail:
  li t5, 0xf0000108
  li t6, 2
  sw t6, 0(t5)
1: j 1b

.section .text.ddr, "ax"
ddr_entry:
  la s3, pressure_data
  li s4, 384                 // 6 KiB of dirty lines around repeated traps
  li s5, 0
  li s2, 0
.Lpressure:
  slli t0, s5, 4
  add t0, s3, t0
  sw s5, 0(t0)
  lw t1, 0(t0)
  bne t1, s5, _fail

  andi t2, s5, 1
  bnez t2, .Lillegal
  li s0, 11
  la s1, .Lecall
.Lecall:
  ecall
  j .Lcontinued
.Lillegal:
  li s0, 2
  la s1, .Lbadword
.Lbadword:
  .word 0xffffffff
.Lcontinued:
  addi s5, s5, 1
  blt s5, s4, .Lpressure
  bne s2, s4, _fail
  PASS
  FAIL

.section .bss.ddr, "aw", @nobits
.align 4
pressure_data: .space 6144
