// Bit-operation hazards across loads, long arithmetic, traps and redirects.
  csrr s10,mhartid
  slli s4,s10,7
  li t0,0x3800
  add s4,s4,t0
  li s1,0x123
  li s2,7
  sw s1,0(s4)

// Feed each result to both input registers of a bit instruction.
.macro INBOUND tag, producer
  \producer
inbound_\tag\()_rs1: andn t2,t0,s2
  \producer
inbound_\tag\()_rs2: andn t2,s2,t0
.endm
  INBOUND load, "lw t0,0(s4)"
  INBOUND mul, "mul t0,s1,s2"
  INBOUND div, "divu t0,s1,s2"
  csrw mscratch,s1
  INBOUND csr, "csrr t0,mscratch"
  INBOUND lr, "lr.w t0,(s4)"
  lr.w t4,(s4)
  INBOUND sc, "sc.w t0,s1,(s4)"
  INBOUND amo, "amoadd.w t0,s1,(s4)"
  INBOUND b, "sh1add t0,s1,s2"
  jal t0,1f
1:
inbound_link_rs1: andn t2,t0,s2
  jal t0,1f
1:
inbound_link_rs2: andn t2,s2,t0

  li t0,0x55
  sh1add x0,s1,s2
zero_no_forward: add t2,x0,t0
  CHECK_EQ t2,0x55
  andn t0,x0,s2
  CHECK_EQ t0,0
  andn t0,s1,x0
  bne t0,s1,_fail
  sh1add t0,s1,s2
  andn t0,s2,s1
competing_writer: add t2,t0,x0
  CHECK_EQ t2,4

// Stall a bit instruction in execute. The next ordinary instruction must use its own operands.
  li s1,17
  li s2,9
  .balign 16
  lw t4,64(s4)
held_b: sh1add t0,s1,s2
  addi t2,t0,1
  CHECK_EQ t2,44
  addi t2,s1,1
  CHECK_EQ t2,18

// A branch in execute cancels the younger bit instruction in decode.
  li t0,0x66
  .balign 16
  beq x0,x0,redirect_target
squashed_redirect: sh1add t0,s1,s2
redirect_target:
  CHECK_EQ t0,0x66

// A trap must preserve the older bit instruction and cancel the younger one.
  la t0,ctrl_handler
  csrw mtvec,t0
  li x3,0x13579bdf
  li s7,1
  la s8,ctrl_illegal
  la s9,ctrl_resume
  .balign 16
older_b: sh1add t0,s1,s2
ctrl_illegal: .word 0xffffffff
squashed_trap: andn t0,s1,s2
ctrl_resume:
  CHECK_EQ t0,43
  bnez s7,_fail
resumed_b: rori t2,s1,1

// A jump in decode must let the older bit instruction finish.
  .balign 16
b_before_jal: sh1add t0,s1,s2
  jal t4,jal_target
  andn t0,s1,s2
jal_target:
  CHECK_EQ t0,43
  j ctrl_end
.balign 4
ctrl_handler:
  csrr t3,mcause
  li t4,2
  bne t3,t4,_fail
  csrr t3,mepc
  bne t3,s8,_fail
  csrr t3,mtval
  bnez t3,_fail
  addi s7,s7,-1
  csrw mepc,s9
  .balign 16
  mret
squashed_mret: andn t0,s1,s2
ctrl_end:
