// Exchange data and flags within a cache bank and across banks.
#include "mcore4_common.inc"

.section .text.start, "ax"
.global _start
_start:
  la t0, ddr_entry
  jr t0

.section .text.ddr, "ax"
ddr_entry:
  MCORE4_RELEASE
  beqz a0, hart0
  li t0, 1
  beq a0, t0, hart1
  li t0, 2
  beq a0, t0, hart2
  j hart3

hart0:
  la s0, diff_data_01
  li s1, 0x13579bdf
  sw s1, 0(s0)
  la s0, diff_flag_01
  li s1, 1
  sw s1, 0(s0)
  la s0, diff_flag_10
1: lw s1, 0(s0)
  beqz s1, 1b
  la s0, diff_data_10
  lw s1, 0(s0)
  QCHECK s1, 0x2468ace0
  j done

hart1:
  la s0, diff_flag_01
1: lw s1, 0(s0)
  beqz s1, 1b
  la s0, diff_data_01
  lw s1, 0(s0)
  QCHECK s1, 0x13579bdf
  la s0, diff_data_10
  li s1, 0x2468ace0
  sw s1, 0(s0)
  la s0, diff_flag_10
  li s1, 1
  sw s1, 0(s0)
  j done

hart2:
  la s0, same_data_23
  li s1, 0x55aa1234
  sw s1, 0(s0)
  la s0, same_flag_23
  li s1, 1
  sw s1, 0(s0)
  la s0, same_flag_32
1: lw s1, 0(s0)
  beqz s1, 1b
  la s0, same_data_32
  lw s1, 0(s0)
  QCHECK s1, 0xaa55fedc
  j done

hart3:
  la s0, same_flag_23
1: lw s1, 0(s0)
  beqz s1, 1b
  la s0, same_data_23
  lw s1, 0(s0)
  QCHECK s1, 0x55aa1234
  la s0, same_data_32
  li s1, 0xaa55fedc
  sw s1, 0(s0)
  la s0, same_flag_32
  li s1, 1
  sw s1, 0(s0)
done:
  MCORE4_FINISH
_fail:
  MCORE4_FAIL

.section .bss.ddr, "aw", @nobits
.align 6
diff_data_01: .space 16              // bank 0
diff_flag_01: .space 16              // bank 1
diff_data_10: .space 16              // bank 2
diff_flag_10: .space 16              // bank 3
.align 6
same_data_23: .space 64              // bank 0, line A
same_flag_23: .space 32              // bank 0, line B
same_data_32: .space 64              // bank 2, line C
same_flag_32: .space 16              // bank 2, line D
MCORE4_SHARED_BSS
