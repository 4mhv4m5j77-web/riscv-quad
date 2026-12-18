// Loads and stores at the edges of the boot, DDR and device windows.
#include "common.inc"
.option arch, +a
.option norvc

.macro MEMORY_OK base, offset, value
  li t0, \base
  li t1, \value
  sw t1, \offset(t0)
  lw t2, \offset(t0)
  CHECK_EQ t2, \value
.endm

.macro PERIPH_ZERO base, offset
  li t0, \base
  lw t1, \offset(t0)
  CHECK_EQ t1, 0
.endm

// Check that loads and stores fault at the same address with their respective causes.
.macro FAULT_PAIR base, offset
  li t0, \base
  li a0, 0x5a5aa5a5
  li s0, 5
  la s1, .Lload_fault\@
  la s2, .Lload_resume\@
.Lload_fault\@:
  lw a0, \offset(t0)
.Lload_resume\@:
  CHECK_EQ a0, 0x5a5aa5a5

  li t0, \base
  li a1, 0x12345678
  li s0, 7
  la s1, .Lstore_fault\@
  la s2, .Lstore_resume\@
.Lstore_fault\@:
  sw a1, \offset(t0)
.Lstore_resume\@:
.endm

.macro FAULT_LOAD base, offset
  li t0, \base
  li a0, 0x5a5aa5a5
  li s0, 5
  la s1, .Lone_load_fault\@
  la s2, .Lone_load_resume\@
.Lone_load_fault\@:
  lw a0, \offset(t0)
.Lone_load_resume\@:
  CHECK_EQ a0, 0x5a5aa5a5
.endm

.section .text.start, "ax"
.global _start
_start:
  // Run from DDR so the test can overwrite boot RAM.
  j boot_to_ddr
boot_to_ddr:
  la t0, ddr_entry
  jr t0

  // Give the last word of boot RAM a known value.
  .org 0x3ffc
boot_last_word:
  .word 0xb0073ffc

.section .text.ddr, "ax"
ddr_entry:
  la t0, trap_handler
  csrw mtvec, t0
  li s3, 0                         // observed trap count
  li s4, 0                         // sum of observed causes

  // Reach the boot RAM boundaries with offsets that stay on a page or cross into the next or previous page.
  MEMORY_OK 0x00000000,  0, 0xb0000000       // first
  MEMORY_OK 0x00003ffc,  0, 0xb0003ffc       // last
  FAULT_PAIR 0xfffffffc, 0                   // one word before
  FAULT_PAIR 0x00004000, 0                   // one word after

  MEMORY_OK 0xfffffff8,  8, 0xb0000000       // first
  FAULT_PAIR 0x00003ff8, 8                   // one word after

  MEMORY_OK 0x00004004, -8, 0xb0003ffc       // last
  FAULT_PAIR 0x00000004, -8                  // one word before

  MEMORY_OK 0x00000008, -8, 0xb0000000       // first
  MEMORY_OK 0x00003ffd, -1, 0xb0003ffc       // last
  FAULT_PAIR 0xfffffffd, -1                  // one word before
  FAULT_PAIR 0x00004008, -8                  // one word after

  // Check addresses on either side of the page carry.
  MEMORY_OK 0x00002ff8,  8, 0xb0003000       // effective address 0x3000
  FAULT_PAIR 0xffffeff8, 8                   // effective address 0xfffff000
  MEMORY_OK 0x00001004, -8, 0xb0000ffc       // effective address 0x0ffc
  FAULT_PAIR 0x00005004, -8                  // effective address 0x4ffc

  // This test also runs with 256 KiB of DDR. Its last usable word is 0x4003fffc.
  MEMORY_OK 0x40000000,  0, 0xd0000000       // first DDR word
  MEMORY_OK 0x4003fffc,  0, 0xd003fffc       // final backed word
  FAULT_PAIR 0x3ffffffc, 0                   // word before DDR
  FAULT_PAIR 0x50000000, 0                   // word after DDR

  MEMORY_OK 0x3ffffff8,  8, 0xd0000000       // first DDR word
  FAULT_PAIR 0x4ffffff8, 8                   // after DDR

  MEMORY_OK 0x40040004, -8, 0xd003fffc       // final backed word
  FAULT_PAIR 0x40000004, -8                  // word before DDR

  MEMORY_OK 0x40000008, -8, 0xd0000000       // first DDR word
  MEMORY_OK 0x4003fffd, -1, 0xd003fffc       // final backed word
  FAULT_PAIR 0x3ffffffd, -1                  // word before DDR
  FAULT_PAIR 0x50000008, -8                  // word after DDR

  // Check both sides of the page-carry decode.
  FAULT_PAIR 0x3fffeff8, 8                   // effective address 0x3ffff000
  MEMORY_OK 0x40001004, -8, 0xd0000ffc       // effective address 0x40000ffc
  FAULT_PAIR 0x50001004, -8                  // effective address 0x50000ffc

  // Both ends of the peripheral window read as zero here.
  PERIPH_ZERO 0xf0000000,  0                 // first
  PERIPH_ZERO 0xf0000ffc,  0                 // last
  FAULT_PAIR 0xeffffffc, 0                   // one word before
  FAULT_PAIR 0xf0001000, 0                   // one word after

  // The last two words of the one-core UART read zero even after writes.
  li t0, 0xf0000000
  li t1, -1
  sw t1, 8(t0)
  sw t1, 12(t0)
  PERIPH_ZERO 0xf0000000, 8
  PERIPH_ZERO 0xf0000000, 12

  PERIPH_ZERO 0xeffffff8,  8                 // first
  FAULT_PAIR 0xefffeff8, 8                   // effective address 0xeffff000
  FAULT_PAIR 0xf0000ff8, 8                   // one word after

  PERIPH_ZERO 0xf0001004, -8                 // last
  FAULT_PAIR 0xf0000004, -8                  // one word before
  FAULT_PAIR 0xf0002004, -8                  // effective address 0xf0001ffc

  PERIPH_ZERO 0xf0000008, -8                 // first
  PERIPH_ZERO 0xf0000ffd, -1                 // last
  FAULT_PAIR 0xeffffffd, -1                  // one word before
  FAULT_PAIR 0xf0001008, -8                  // one word after

  // Address arithmetic wraps at 32 bits. Address zero holds the earlier boot write.
  li t0, 0xfffffff8
  lw t1, 8(t0)
  CHECK_EQ t1, 0xb0000000
  FAULT_LOAD 0x00000004, -8

  // 48 traps from 24 load/store fault pairs plus the final wrap load.
  CHECK_EQ s3, 49
  CHECK_EQ s4, 293
  PASS

.align 2
trap_handler:
  csrr t0, mcause
  bne t0, s0, _fail
  addi s3, s3, 1
  add s4, s4, t0
  csrr t0, mepc
  bne t0, s1, _fail
  csrr t0, mtval
  bnez t0, _fail
  csrw mepc, s2
  mret
  FAIL
