/****************************************************************************
 * nuttx/port/chip/mcore_smpcall.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Interrupts from core to core.  In place of NuttX's riscv_smpcall.c, whose
 * handler does the work that another core asked for and then clears the
 * interrupt: a request that comes in between is lost.  Here it clears first.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <strings.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>

#include "chip.h"
#include "riscv_ipi.h"
#include "sched/sched.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: riscv_smp_call_handler
 *
 * Description:
 *   The software interrupt: another core has queued a call for this one, or
 *   a task to run.
 *
 ****************************************************************************/

int riscv_smp_call_handler(int irq, void *c, void *arg)
{
  struct tcb_s *tcb;
  int cpu = this_cpu();
  irqstate_t flags;

  riscv_ipi_clear(cpu);

  /* NuttX's handler takes its own lock and then, to report back, this one.
   * A core that asks for a call takes them the other way round, so the two
   * could wait for each other for ever.
   */

  flags = enter_critical_section();
  nxsched_smp_call_handler(irq, c, arg);
  leave_critical_section(flags);

  tcb = current_task(cpu);
  riscv_savecontext(tcb);
  nxsched_process_delivered(cpu);
  tcb = current_task(cpu);
  riscv_restorecontext(tcb);

  return OK;
}

/****************************************************************************
 * Name: up_send_smp_sched
 *
 * Description:
 *   Have a core look for a task that has been delivered to it.
 *
 ****************************************************************************/

int up_send_smp_sched(int cpu)
{
  riscv_ipi_send(cpu);
  return OK;
}

/****************************************************************************
 * Name: up_send_smp_call
 *
 * Description:
 *   Have each core of a set look at its queue of calls.
 *
 ****************************************************************************/

void up_send_smp_call(cpu_set_t cpuset)
{
  int cpu;

  for (; cpuset != 0; cpuset &= ~(1 << cpu))
    {
      cpu = ffs(cpuset) - 1;
      riscv_ipi_send(cpu);
    }
}
