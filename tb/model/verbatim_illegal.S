// An unsupported instruction must survive ELF loading byte for byte.
.section .text, "ax"
.global _start
_start:
  .byte 0x01, 0x00, 0x00, 0x00
.section .signature, "aw"
.global begin_signature
.global end_signature
begin_signature:
end_signature:
