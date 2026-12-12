/****************************************************************************
 * nuttx/port/chip/mcore_cpustart.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Start-up of the cores other than the first.  In place of NuttX's
 * riscv_cpustart.c, which starts a core by sending it one interrupt: the
 * core clears its interrupts before it waits for that one, so it can wipe
 * it and wait for ever.  Here they signal each other through memory.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdbool.h>

#include <nuttx/arch.h>
#include <nuttx/compiler.h>

#include "chip.h"
#include "init/init.h"
#include "riscv_ipi.h"
#include "sched/sched.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Core 0 tells a core to start, and the core tells that it has.  Not in .bss:
 * the cores look at the first of these before core 0 has cleared that.
 */

static volatile bool g_cpu_go[CONFIG_SMP_NCPUS] locate_data(".data");
static volatile bool g_cpu_up[CONFIG_SMP_NCPUS] locate_data(".data");

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mcore_cpu_boot
 *
 * Description:
 *   First C code of cores 1 and up, entered from __start on the idle task's
 *   stack and with interrupts off.  It does not return.
 *
 ****************************************************************************/

void mcore_cpu_boot(int cpu)
{
  while (!g_cpu_go[cpu]);

#ifdef CONFIG_STACK_COLORATION
  riscv_stack_color(this_task()->stack_base_ptr, 0);
#endif

  /* No other core sends this one an interrupt before g_cpu_up */

  riscv_ipi_clear(cpu);
  up_enable_irq(RISCV_IRQ_SOFT);

  g_cpu_up[cpu] = true;

  up_irq_enable();
  nx_idle_trampoline();
}

/****************************************************************************
 * Name: up_cpu_start
 *
 * Description:
 *   Called by NuttX on core 0, once for each other core.
 *
 ****************************************************************************/

int up_cpu_start(int cpu)
{
  g_cpu_go[cpu] = true;

  while (!g_cpu_up[cpu]);

  return OK;
}
