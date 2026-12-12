// Store a signature word and terminate through the exit register.
.section .text
.global _start
_start:
  lui x1, %hi(begin_signature)
  addi x1, x1, %lo(begin_signature)
  lui x2, 0x11223
  addi x2, x2, 0x344
  sw x2, 0(x1)
  lui x3, 0xf0000
  addi x3, x3, 0x108
  sw x0, 0(x3)
.section .signature, "aw"
.global begin_signature
.global end_signature
begin_signature:
  .word 0
end_signature:
