// Trap entry, machine status changes and return to interrupted code.
#include "common.inc"
.option arch, +zicsr

.section .text.start, "ax"
.global _start
_start:
  la t0, flow_handler
  csrw mtvec, t0

  // Check that trap entry saves MIE in MPIE and mret restores MIE.
  li t0, 8
  csrw mstatus, t0
  li s0, 1
  la s1, first_ecall
  la s2, after_first
first_ecall:
  ecall
after_first:
  csrr t0, mstatus
  CHECK_EQ t0, 0x00001888

  // A fault inside the handler replaces mepc and mcause with those of the nested trap.
  li s0, 2
  la s1, outer_ebreak
  la s2, after_nested
outer_ebreak:
  ebreak
after_nested:
  csrr t0, mcause
  CHECK_EQ t0, 2
  csrr t0, mepc
  la t1, after_nested
  bne t0, t1, _fail
  csrr t0, mstatus
  CHECK_EQ t0, 0x00001880

  // This chip treats WFI as a no-op.
  li s4, 7
  .word 0x10500073
  addi s4, s4, 1
  CHECK_EQ s4, 8
  PASS

.align 2
flow_handler:
  li t0, 1
  beq s0, t0, first_handler
  li t0, 2
  beq s0, t0, outer_handler
  li t0, 3
  beq s0, t0, nested_handler
  j _fail

first_handler:
  csrr t0, mcause
  li t1, 11
  bne t0, t1, _fail
  csrr t0, mepc
  bne t0, s1, _fail
  csrr t0, mstatus
  CHECK_EQ t0, 0x00001880
  csrw mepc, s2
  mret

outer_handler:
  csrr t0, mcause
  li t1, 3
  bne t0, t1, _fail
  csrr t0, mepc
  bne t0, s1, _fail
  csrr t0, mstatus
  CHECK_EQ t0, 0x00001880
  li s0, 3
nested_illegal:
  .word 0xffffffff
  j _fail // nested handler must redirect past the interrupted handler

nested_handler:
  csrr t0, mcause
  li t1, 2
  bne t0, t1, _fail
  csrr t0, mepc
  la t1, nested_illegal
  bne t0, t1, _fail
  csrr t0, mstatus
  CHECK_EQ t0, 0x00001800
  csrw mepc, s2
  mret

  FAIL
