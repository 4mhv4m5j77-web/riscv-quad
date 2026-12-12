// An illegal instruction followed by repeated traps at the reset vector.
.section .text, "ax"
.global _start
_start:
  .word 0xffffffff
.section .signature, "aw"
.global begin_signature
.global end_signature
begin_signature:
end_signature:
