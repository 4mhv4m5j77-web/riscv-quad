// Shared trap setup and checks for cause, fault PC and return address.
.option arch, +zicsr

.macro INSTALL_TRAP_HANDLER
  la t0, trap_handler
  csrw mtvec, t0
.endm

// The standard directed handler checks cause, fault PC, and hardwired mtval,
// then resumes at s2. Tests keep their expected cause/PC in s0/s1.
.macro STANDARD_TRAP_HANDLER irqs=0, before_return
  .align 2
trap_handler:
  .if \irqs
    csrr a6, mcause
    bgez a6, 1f
    addi a7, a7, 1
    mret
1:  mv t0, a6
  .else
    csrr t0, mcause
  .endif
  bne t0, s0, _fail
  csrr t0, mepc
  bne t0, s1, _fail
  csrr t0, mtval
  bnez t0, _fail
  csrw mepc, s2
  .ifnb \before_return
    \before_return
  .endif
  mret
.endm

.macro TRAP_WORD encoding, cause
  li a0, 0x5a5aa5a5
  li s0, \cause
  la s1, .Lfault\@
  la s2, .Lresume\@
.Lfault\@:
  .word \encoding
.Lresume\@:
  CHECK_EQ a0, 0x5a5aa5a5
.endm
