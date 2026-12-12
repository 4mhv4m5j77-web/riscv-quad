// Copy the configured hart count into the signature before exiting.
.section .text
.global _start
_start:
  lui x1, %hi(begin_signature)
  addi x1, x1, %lo(begin_signature)
  lui x3, 0xf0000
  addi x3, x3, 0x104
  lw x2, 0(x3)
  sw x2, 0(x1)
  sw x0, 4(x3)
.section .signature, "aw"
.global begin_signature
.global end_signature
begin_signature:
  .word 0
end_signature:
