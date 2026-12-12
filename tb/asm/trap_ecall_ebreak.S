// Environment calls and breakpoints enter the machine trap handler.
#include "common.inc"
#include "trap_common.inc"

.section .text.start, "ax"
.global _start
_start:
  INSTALL_TRAP_HANDLER

  li s0, 11
  la s1, ecall_site
  la s2, after_ecall
ecall_site:
  ecall
after_ecall:
  li s0, 3
  la s1, ebreak_site
  la s2, after_ebreak
ebreak_site:
  ebreak
after_ebreak:
  PASS

  STANDARD_TRAP_HANDLER
  FAIL
