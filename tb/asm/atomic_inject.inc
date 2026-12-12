// Responder controls that make a second hart access the reserved line.
.equ INJECT_TARGET,     0xf0000f00
.equ INJECT_DATA,       0xf0000f04
.equ INJECT_STORE,      0xf0000f10
.equ INJECT_AMOADD,     0xf0000f14
.equ INJECT_LR,         0xf0000f18
.equ INJECT_SC_SUCCESS, 0xf0000f1c
.equ INJECT_SC_FAIL,    0xf0000f20

.macro INJECT_CONFIG target, data
  li t3, INJECT_TARGET
  sw \target, 0(t3)
  li t3, INJECT_DATA
  sw \data, 0(t3)
.endm

.macro INJECT_TRIGGER address
  li t3, \address
  lw x0, 0(t3)
.endm
