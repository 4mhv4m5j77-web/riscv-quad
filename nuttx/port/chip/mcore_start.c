/****************************************************************************
 * nuttx/port/chip/mcore_start.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>

#include <nuttx/init.h>

#include "chip.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mcore_start
 *
 * Description:
 *   First C code, entered from __start on the boot core with a stack and
 *   with interrupts off.  .data is already in place: the loader writes the
 *   whole image to RAM.
 *
 ****************************************************************************/

void mcore_start(void)
{
  uint32_t *dest;

  /* Clear .bss word by word, because memset() may rely on it */

  for (dest = (uint32_t *)_sbss; dest < (uint32_t *)_ebss; )
    {
      *dest++ = 0;
    }

#ifdef USE_EARLYSERIALINIT
  riscv_earlyserialinit();
#endif

  nx_start();

  /* nx_start() does not return */

  for (; ; );
}
