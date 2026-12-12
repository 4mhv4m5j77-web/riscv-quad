/****************************************************************************
 * nuttx/port/chip/mcore_head.S
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <arch/csr.h>

#include "chip.h"
#include "riscv_macros.S"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: __start
 *
 * Description:
 *   The loader sends all four cores here, at about the same time.
 *
 ****************************************************************************/

  .section .text
  .global  __start

__start:

  /* No interrupts until NuttX has set up its handlers */

  csrw  CSR_MIE, zero

  csrr  a0, CSR_MHARTID
  li    t1, CONFIG_SMP_NCPUS
  blt   a0, t1, 2f

  /* NuttX does not use this core: wait here, touching no memory.  WFI does
   * not wait on this hardware, so the jump is what holds the core.
   */

1:
  wfi
  j     1b

2:
  riscv_set_inital_sp MCORE_IDLESTACK_BASE, SMP_STACK_SIZE, a0

  la    t0, __trap_vec
  csrw  CSR_MTVEC, t0

#ifdef CONFIG_SMP
  bnez  a0, 3f
#endif
  j     mcore_start

#ifdef CONFIG_SMP
3:
  j     mcore_cpu_boot
#endif
