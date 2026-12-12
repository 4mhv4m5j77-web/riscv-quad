// Each hart checks that faulting atomics trap before reaching a device.
#include "mcore4_common.inc"
.section .text.start, "ax"
.global _start
_start: la t0, ddr_entry
  jr t0
.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  la t0, trap_handler
  csrw mtvec, t0
  la s4, atomic_targets
  slli t0, a0, 4
  add s4, s4, t0
  li t0, 0x12340000
  add t0, t0, a0
  sw t0, 0(s4)
  li s5, 0xf0000200
  addi s6, s4, 1

  li t3, 0x5a5aa5a5
  li s0, 5
  la s1, f_lr_per
  la s2, r_lr_per
f_lr_per: lr.w t3, (s5)
r_lr_per: QCHECK t3, 0x5a5aa5a5
  li t4, 0xcafebabe
  li s0, 7
  la s1, f_sc_per
  la s2, r_sc_per
f_sc_per: sc.w t3, t4, (s5)
r_sc_per: QCHECK t3, 0x5a5aa5a5
  li s0, 7
  la s1, f_am_per
  la s2, r_am_per
f_am_per: amoadd.w t3, t4, (s5)
r_am_per: QCHECK t3, 0x5a5aa5a5
  li s0, 4
  la s1, f_lr_mis
  la s2, r_lr_mis
f_lr_mis: lr.w t3, (s6)
r_lr_mis: QCHECK t3, 0x5a5aa5a5
  li s0, 6
  la s1, f_sc_mis
  la s2, r_sc_mis
f_sc_mis: sc.w t3, t4, (s6)
r_sc_mis: QCHECK t3, 0x5a5aa5a5
  li s0, 6
  la s1, f_am_mis
  la s2, r_am_mis
f_am_mis: amoadd.w t3, t4, (s6)
r_am_mis: QCHECK t3, 0x5a5aa5a5
  MCORE4_FINISH

.align 2
trap_handler:
  csrr t0, mcause
  bne t0, s0, _fail
  csrr t0, mepc
  bne t0, s1, _fail
  csrw mepc, s2
  mret
_fail: MCORE4_FAIL
.section .bss.ddr, "aw", @nobits
.align 6
atomic_targets: .space 64
MCORE4_SHARED_BSS
