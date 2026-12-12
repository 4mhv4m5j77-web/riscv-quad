/****************************************************************************
 * nuttx/port/chip/include/irq.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

#ifndef __MCORE_CHIP_INCLUDE_IRQ_H
#define __MCORE_CHIP_INCLUDE_IRQ_H

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* There is no interrupt controller: the three machine interrupts are the
 * only ones, and NuttX already numbers them.
 */

#define NR_IRQS  (RISCV_IRQ_MEXT + 1)

#endif /* __MCORE_CHIP_INCLUDE_IRQ_H */
