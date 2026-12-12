/****************************************************************************
 * nuttx/port/chip/hardware/mcore_memorymap.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

#ifndef __MCORE_CHIP_HARDWARE_MCORE_MEMORYMAP_H
#define __MCORE_CHIP_HARDWARE_MCORE_MEMORYMAP_H

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* docs/architecture.md describes the devices */

#define MCORE_UART0_BASE     0xf0000000

/* Machine timer: one counter, one compare register per core.  Both are 64
 * bits wide and count core clocks.
 */

#define MCORE_MTIMECMP(hart) (0xf0000200 + 8 * (hart))
#define MCORE_MTIME          0xf0000280

/* Software interrupt: one register per core, whose bit 0 interrupts that
 * core.  NuttX's riscv_ipi.h wants the first one's address under this name.
 */

#define RISCV_IPI            0xf0000300

#endif /* __MCORE_CHIP_HARDWARE_MCORE_MEMORYMAP_H */
