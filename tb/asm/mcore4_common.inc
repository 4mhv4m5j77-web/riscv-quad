// Startup and exit helpers for the four-core chip.
.option arch, +a

.macro QCHECK reg, imm
  .ifc \reg, t6
    .error "QCHECK: the operand may not be t6"
  .endif
  .ifc \reg, x31
    .error "QCHECK: the operand may not be x31 (t6)"
  .endif
  li t6, \imm
  bne \reg, t6, _fail
.endm

.macro MCORE4_RELEASE
  csrr a0, mhartid
  bnez a0, 1f
  la t0, boot_go
  li t1, 1
  sw t1, 0(t0)
1:
  la t0, boot_go
2:
  lw t1, 0(t0)
  beqz t1, 2b
.endm

// Hart 0 waits for every hart to finish. Each hart then writes SIM_EXIT.
.macro MCORE4_FINISH
  la t0, done_slots
  slli t1, a0, 4
  add t0, t0, t1
  li t2, 1
  sw t2, 0(t0)
  bnez a0, 3f
  la t0, done_slots
2:
  lw t1, 0(t0)
  lw t2, 16(t0)
  lw t3, 32(t0)
  lw t4, 48(t0)
  and t1, t1, t2
  and t1, t1, t3
  and t1, t1, t4
  beqz t1, 2b
  la t0, exit_go
  li t1, 1
  sw t1, 0(t0)
3:
  la t0, exit_go
4:
  lw t1, 0(t0)
  beqz t1, 4b
  li t0, 0xf0000108
  li t1, 1
  sw t1, 0(t0)
5: j 5b
.endm

.macro MCORE4_FAIL
  li t0, 0xf0000108
  li t1, 2
  sw t1, 0(t0)
1: j 1b
.endm

.macro MCORE4_SHARED_BSS
  .section .bss.ddr, "aw", @nobits
  .align 6
boot_go:   .word 0
  .space 12
done_slots: .space 64
exit_go:   .word 0
.endm
