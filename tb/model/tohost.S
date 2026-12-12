// Stop immediately after the first passing tohost store.
.section .text
.global _start
_start:
  la x1, tohost
  li x2, 1
  sw x2, 0(x1)
  j .
.section .signature,"aw"
.global tohost
tohost: .word 0
