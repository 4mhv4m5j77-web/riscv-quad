// Atomic accesses and faults across address-window boundaries.
#include "common.inc"
.option arch, +a
.option norvc

.macro ATOMIC_OK address, initial, replacement
  li t0, \address
  li t1, \initial
  sw t1, 0(t0)
  lr.w t2, (t0)
  CHECK_EQ t2, \initial
  li t3, \replacement
  sc.w t4, t3, (t0)
  CHECK_EQ t4, 0
  lw t4, 0(t0)
  CHECK_EQ t4, \replacement
  li t3, 3
  amoadd.w.aqrl t4, t3, (t0)
  CHECK_EQ t4, \replacement
  lw t4, 0(t0)
  li t3, (\replacement + 3)
  bne t4, t3, _fail
.endm

.macro BAD_LR address, cause
  li t0, \address
  li a0, 0x5a5aa5a5
  li s0, \cause
  la s1, .Lbad_lr\@
  la s2, .Lafter_lr\@
.Lbad_lr\@:
  lr.w a0, (t0)
.Lafter_lr\@:
  CHECK_EQ a0, 0x5a5aa5a5
.endm

.macro BAD_SC address, cause
  li t0, \address
  li a0, 0x5a5aa5a5
  li a1, 0x12345678
  li s0, \cause
  la s1, .Lbad_sc\@
  la s2, .Lafter_sc\@
.Lbad_sc\@:
  sc.w a0, a1, (t0)
.Lafter_sc\@:
  CHECK_EQ a0, 0x5a5aa5a5
.endm

.macro BAD_AMO address, cause
  li t0, \address
  li a0, 0x5a5aa5a5
  li a1, 0x12345678
  li s0, \cause
  la s1, .Lbad_amo\@
  la s2, .Lafter_amo\@
.Lbad_amo\@:
  amoadd.w.aqrl a0, a1, (t0)
.Lafter_amo\@:
  CHECK_EQ a0, 0x5a5aa5a5
.endm

.macro BAD_ATOMIC_SET address, lr_cause, store_cause
  BAD_LR  \address, \lr_cause
  BAD_SC  \address, \store_cause
  BAD_AMO \address, \store_cause
.endm

.section .text.start, "ax"
.global _start
_start:
  la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  la t0, trap_handler
  csrw mtvec, t0
  li s3, 0                         // observed trap count
  li s4, 0                         // sum of observed causes

  // Ordinary loads can read VERSION. LR there faults as a load and SC and AMO fault as stores.
  BAD_ATOMIC_SET 0xf0000100, 5, 7

  // Misaligned addresses trap for alignment even when they also fall outside RAM.
  BAD_ATOMIC_SET 0xf0000001, 4, 6
  BAD_ATOMIC_SET 0xf0001001, 4, 6
  BAD_ATOMIC_SET 0x3fffffff, 4, 6
  BAD_ATOMIC_SET 0x50000001, 4, 6

  // Check the first and last lines of the 256 KiB test RAM.
  ATOMIC_OK 0x40000000, 0xa0000001, 0xa0000011
  ATOMIC_OK 0x4003fff0, 0xa003fff0, 0xa003ff10
  ATOMIC_OK 0x4003fffc, 0xa003fffc, 0xa003ff1c

  CHECK_EQ s3, 15
  CHECK_EQ s4, 83
  PASS

.align 2
trap_handler:
  csrr t0, mcause
  bne t0, s0, _fail
  addi s3, s3, 1
  add s4, s4, t0
  csrr t0, mepc
  bne t0, s1, _fail
  csrr t0, mtval
  bnez t0, _fail
  csrw mepc, s2
  mret
  FAIL
