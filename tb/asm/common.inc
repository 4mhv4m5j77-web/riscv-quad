// Single-hart equality checks and pass and fail exits.
.macro CHECK_EQ reg, value
  .ifc \reg,t5
    .error "CHECK_EQ needs t5 as scratch"
  .endif
  .ifc \reg,x30
    .error "CHECK_EQ needs x30 as scratch"
  .endif
  li t5, \value
  bne \reg, t5, _fail
.endm

.macro PASS
  li t5, 0xf0000108
  li t6, 1
_pass_store:
  sw t6, 0(t5)
1: j 1b
.endm

.macro FAIL
_fail:
  li t5, 0xf0000108
  li t6, 2
  sw t6, 0(t5)
1: j 1b
.endm
