// A halfword write to the exit register terminates execution.
.section .text
.global _start
_start:
  lui x1, 0xf0000
  addi x1, x1, 0x108
  sh x0, 2(x1)
1:
  j 1b
