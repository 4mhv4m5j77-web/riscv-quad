/****************************************************************************
 * nuttx/port/chip/mcore_timerisr.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <assert.h>

#include <nuttx/arch.h>
#include <nuttx/timers/arch_alarm.h>

#include <arch/board/board.h>

#include "chip.h"
#include "riscv_mtimer.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: up_timer_initialize
 *
 * Description:
 *   Start the system timer.  The hardware is the standard RISC-V machine
 *   timer, so NuttX's own driver runs it; it counts the core clock.
 *
 ****************************************************************************/

void up_timer_initialize(void)
{
  struct oneshot_lowerhalf_s *lower;

  /* If the timer does not count, NuttX would hang at its first prompt:
   * stop here instead.
   */

  if (getreg32(MCORE_MTIME) == getreg32(MCORE_MTIME))
    {
      PANIC();
    }

  lower = riscv_mtimer_initialize(MCORE_MTIME, MCORE_MTIMECMP(0),
                                  RISCV_IRQ_MTIMER, BOARD_CORE_CLOCK);
  DEBUGASSERT(lower != NULL);

  up_alarm_set_lowerhalf(lower);
}
