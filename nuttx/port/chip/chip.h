/****************************************************************************
 * nuttx/port/chip/chip.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

#ifndef __MCORE_CHIP_CHIP_H
#define __MCORE_CHIP_CHIP_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include "riscv_internal.h"

#include "riscv_percpu.h"

#include "hardware/mcore_memorymap.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* The idle tasks' stacks, one per core, start where .bss ends.  The heap
 * follows them.
 */

#define MCORE_IDLESTACK_BASE  _ebss

/****************************************************************************
 * Public Functions Prototypes
 ****************************************************************************/

#ifndef __ASSEMBLY__

void mcore_start(void);
void mcore_cpu_boot(int cpu);

#else

/****************************************************************************
 * Assembly Macros
 ****************************************************************************/

/* Switch to this core's interrupt stack.  NuttX has this for one core. */

#ifdef CONFIG_SMP
.macro  setintstack tmp0, tmp1
  riscv_mhartid \tmp0
  li    \tmp1, STACK_ALIGN_DOWN(CONFIG_ARCH_INTERRUPTSTACK)
  mul   \tmp1, \tmp0, \tmp1
  la    \tmp0, g_intstacktop
  sub   sp, \tmp0, \tmp1
.endm
#endif

#endif /* __ASSEMBLY__ */

#endif /* __MCORE_CHIP_CHIP_H */
