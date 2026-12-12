// Order a remote write between LR and SC after eviction.
#include "mcore4_common.inc"

.equ SM_RETIRE_GUARD, 64
.equ SM_BANKS, 4
.equ SM_HARTS, 4
#if SM_B_EVICTS
.equ SM_PHASES, 2
#else
.equ SM_PHASES, 1
#endif
.equ SM_CASES, SM_ROLE_COUNT * SM_BANK_COUNT * SM_PHASES

.macro SM_EVICT
  // Read three other lines in the same set to evict the reserved line.
  li t2, 0x2000
  add t3, s0, t2
  lw t4, 0(t3)
  li t2, 0x4000
  add t3, s0, t2
  lw t4, 0(t3)
  li t2, 0x6000
  add t3, s0, t2
  lw t4, 0(t3)
.endm

.section .text.start, "ax"
.global _start
_start:
  la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  li s8, 0                       // case, identical order on every hart
  la s1, phase
  la s2, operation_done
  la s3, retire_threshold
  la s11, case_done
sm_case:
  addi s9, s8, 1                 // epoch: zero is never a live case
  li t0, SM_PHASES
  divu t1, s8, t0
  remu s7, s8, t0                // traffic: control phase 0; X-store phase 1
  li t0, SM_BANK_COUNT
  divu s4, t1, t0                // A role (hart number)
  remu t1, t1, t0                // bank number
  la s0, evict_area
  slli t1, t1, 4
  add s0, s0, t1                 // X = evict_area + bank * line bytes
  addi s5, s4, 1
  andi s5, s5, SM_HARTS - 1      // B = next hart, always distinct from A
  li s6, 0xf0000110
  slli t0, s4, 2
  add s6, s6, t0                 // live SoC commit counter of A
  beq a0, s4, sm_a
  beq a0, s5, sm_b
  j sm_barrier                   // observers touch control sets only

sm_a:
  sw zero, 0(s0)                 // initialize before taking a reservation
  sw zero, 0(s3)                 // prevent B from using the previous threshold
  sw s9, 0(s1)                   // command; also before LR
sm_counter_snapshot:
  lw t0, 0(s6)
  addi t0, t0, SM_RETIRE_GUARD
  sw t0, 0(s3)                   // last own store before SC
  lr.w t1, (s0)
  QCHECK t1, 0
#if !SM_B_EVICTS
  SM_EVICT
#endif
sm_threshold_ready:
sm_a_wait:
  lw t0, 0(s2)
  bne t0, s9, sm_a_wait          // only loads while A is reserved
  li t2, 2
  sc.w t3, t2, (s0)
#if SM_B_EVICTS
  bnez s7, sm_a_invalidated
  QCHECK t3, 0                   // unrelated traffic preserves reservation
  lw t4, 0(s0)
  QCHECK t4, 2                   // successful SC wrote A's value
  j sm_barrier
sm_a_invalidated:
#endif
  QCHECK t3, 1                   // other-hart write must have invalidated X
  lw t4, 0(s0)
  QCHECK t4, 1                   // B's value survived the failed SC
  j sm_barrier

sm_b:
sm_b_phase:
  lw t0, 0(s1)
  bne t0, s9, sm_b_phase
sm_b_threshold:
  lw t1, 0(s3)
  beqz t1, sm_b_threshold
sm_b_retired:
  lw t0, 0(s6)
  bltu t0, t1, sm_b_retired       // LR (+ self-eviction) is now complete
#if SM_B_EVICTS
  // Write to other banks and to other lines in this bank, then evict X with loads.
  // In the first pass B leaves X alone, so A's SC should still succeed.
  li t0, 0
sm_b_other_bank:
  slli t2, t0, 4
  la t3, evict_area
  add t3, t3, t2
  beq t3, s0, sm_b_next_bank
  li t4, 1
  sw t4, 0(t3)
sm_b_next_bank:
  addi t0, t0, 1
  li t2, SM_BANKS
  bltu t0, t2, sm_b_other_bank
  addi t3, s0, 64               // same bank, another line/set
  li t4, 1
  sw t4, 0(t3)
  li t2, 0x2000
  add t3, s0, t2                // same bank/set, another tag
  sw t4, 0(t3)
  SM_EVICT
  beqz s7, sm_b_done            // positive control: no B access to X
#endif
#if SM_KIND == 1
  li t2, 1
  amoadd.w t3, t2, (s0)          // X absent; must steal A's reservation
  QCHECK t3, 0
  j sm_b_done
#elif SM_KIND == 2
  lr.w t1, (s0)                 // refill X and arm B; no store follows LR
  QCHECK t1, 0
  SM_EVICT                      // evict AGAIN, preserving both reservations
  li t2, 1
  sc.w t3, t2, (s0)             // successful SC miss steals A's reservation
  QCHECK t3, 0
  j sm_b_done
#endif
sm_b_store:
  li t2, 1
  sw t2, 0(s0)                  // no intervening X access: definitely a MISS
sm_b_done:
  sw s9, 0(s2)                  // publish completion AFTER B's transaction

sm_barrier:
  // Count completed cases on each hart so a slow hart can see that the others finished.
  slli t0, a0, 4
  add t0, s11, t0
  sw s9, 0(t0)
sm_barrier_wait:
  lw t0, 0(s11)
  bltu t0, s9, sm_barrier_wait
  lw t0, 16(s11)
  bltu t0, s9, sm_barrier_wait
  lw t0, 32(s11)
  bltu t0, s9, sm_barrier_wait
  lw t0, 48(s11)
  bltu t0, s9, sm_barrier_wait
  addi s8, s8, 1
  li t0, SM_CASES
  bltu s8, t0, sm_case
  MCORE4_FINISH
_fail:
  MCORE4_FAIL

.section .bss.ddr, "aw", @nobits
.align 13
evict_area: .space 0x6040
.align 6
phase:          .word 0
operation_done: .word 0
retire_threshold:    .word 0
.align 6
case_done:      .space 64
MCORE4_SHARED_BSS
