/****************************************************************************
 * nuttx/port/chip/mcore_irq.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include "chip.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mcore_irqbit
 *
 * Description:
 *   The bit of the mie register that enables an interrupt, or zero if the
 *   number is not one of the three machine interrupts.
 *
 ****************************************************************************/

static uintreg_t mcore_irqbit(int irq)
{
  switch (irq)
    {
      case RISCV_IRQ_MSOFT:
        return MIE_MSIE;

      case RISCV_IRQ_MTIMER:
        return MIE_MTIE;

      case RISCV_IRQ_MEXT:
        return MIE_MEIE;

      default:
        return 0;
    }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: up_irqinitialize
 ****************************************************************************/

void up_irqinitialize(void)
{
  /* Start with every interrupt source off */

  up_irq_save();
  WRITE_CSR(CSR_MIE, 0);

  riscv_exception_attach();

#ifdef CONFIG_SMP
  /* From the other cores.  Each of those enables its own when it starts. */

  up_enable_irq(RISCV_IRQ_SOFT);
#endif

#ifndef CONFIG_SUPPRESS_INTERRUPTS
  up_irq_enable();
#endif
}

/****************************************************************************
 * Name: up_enable_irq
 *
 * Description:
 *   Enable an interrupt on the core that this runs on.
 *
 ****************************************************************************/

void up_enable_irq(int irq)
{
  SET_CSR(CSR_MIE, mcore_irqbit(irq));
}

/****************************************************************************
 * Name: up_disable_irq
 ****************************************************************************/

void up_disable_irq(int irq)
{
  CLEAR_CSR(CSR_MIE, mcore_irqbit(irq));
}

/****************************************************************************
 * Name: up_irq_enable
 *
 * Description:
 *   Turn interrupts on and return the previous state.
 *
 ****************************************************************************/

irqstate_t up_irq_enable(void)
{
  return READ_AND_SET_CSR(CSR_MSTATUS, MSTATUS_MIE);
}

/****************************************************************************
 * Name: riscv_dispatch_irq
 *
 * Description:
 *   Called for every trap.  'vector' is mcause: an exception's code is its
 *   NuttX IRQ number, an interrupt's code counts from RISCV_IRQ_ASYNC.
 *
 ****************************************************************************/

void *riscv_dispatch_irq(uintreg_t vector, uintreg_t *regs)
{
  int irq = vector & RISCV_IRQ_MASK;

  if ((vector & RISCV_IRQ_BIT) != 0)
    {
      irq += RISCV_IRQ_ASYNC;
    }

  return riscv_doirq(irq, regs);
}
