/****************************************************************************
 * nuttx/port/board/src/arty_appinit.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stddef.h>
#include <stdint.h>

#include <nuttx/board.h>
#include <nuttx/fs/fs.h>

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: board_app_initialize
 *
 * Description:
 *   Called once by the shell before its first prompt: mount the file systems.
 *   Both live in RAM.
 *
 ****************************************************************************/

int board_app_initialize(uintptr_t arg)
{
  int ret;

  ret = nx_mount(NULL, "/proc", "procfs", 0, NULL);
  if (ret < 0)
    {
      return ret;
    }

  return nx_mount(NULL, CONFIG_LIBC_TMPDIR, "tmpfs", 0, NULL);
}
