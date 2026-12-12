// Follow a dirty cache miss immediately with a device read.
#include "common.inc"
.option arch, +a
.option norvc

// P_CACHE_CAP=4096 and P_ASSOC=2 give 128 sets of 16-byte lines. Lines at
// +0x000, +0x800, and +0x1000 therefore conflict in one set. Writing A,
// reading B, then reading C makes A the dirty victim of C's miss.
.macro PACKED_CTRL offset, value
  la s0, packed_data
  addi s0, s0, \offset
  li t0, 0x800
  add s1, s0, t0
  li t0, 0x1000
  add s2, s0, t0
  li t0, \value
  sw t0, 0(s0)              // A: allocate and dirty
  lw t1, 0(s1)              // B: other way; A becomes LRU
  bnez t1, _fail
  lw t2, 0(s2)              // C: dirty-evict A and refill
  lw t3, 0(s3)              // read VERSION on the next instruction
  // Use an independent instruction next. A load-use stall would keep the device address stable
  // and hide a design that sends the response using the current address.
  li t6, 0
  addi t3, t3, -4           // VERSION should be 4
  or t3, t3, t2
  or t3, t3, t1
  bnez t3, _fail
  lw t4, 0(s0)              // reload A after its writeback
  li t5, \value
  bne t4, t5, _fail
.endm

.macro PACKED_SHIM offset, value
  la s0, packed_data
  addi s0, s0, \offset
  li t0, 0x800
  add s1, s0, t0
  li t0, 0x1000
  add s2, s0, t0
  li t0, \value
  sw t0, 0(s0)              // A: allocate and dirty
  lw t1, 0(s1)              // B: other way; A becomes LRU
  bnez t1, _fail
  lw t2, 0(s2)              // C: dirty-evict A and refill
  lw t3, 0(s4)              // read an unused device register on the next instruction
  li t6, 0
  or t3, t3, t2             // unused register should read as zero
  or t3, t3, t1
  bnez t3, _fail
  lw t4, 0(s0)              // prove dirty data survived the routed request
  li t5, \value
  bne t4, t5, _fail
.endm

.section .text.start, "ax"
.global _start
_start:
  li s3, 0xf0000100         // VERSION, exact value 4
  li s4, 0xf0000400         // unallocated page shim, exact value 0

// Alternate between device addresses and cache sets so each request needs a fresh route.
  PACKED_CTRL 0x00, 0x13570101
  PACKED_SHIM 0x10, 0x24680202
  PACKED_CTRL 0x20, 0x35790303
  PACKED_SHIM 0x30, 0x468a0404
  PACKED_CTRL 0x40, 0x579b0505
  PACKED_SHIM 0x50, 0x68ac0606
  PACKED_CTRL 0x60, 0x79bd0707
  PACKED_SHIM 0x70, 0x8ace0808

  PASS
  FAIL

.section .bss.ddr, "aw", @nobits
.balign 4096
packed_data:
  .space 8192
