/****************************************************************************
 * nuttx/apps/utils/sleep_main.c
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: sleep_main
 ****************************************************************************/

int main(int argc, FAR char *argv[])
{
  unsigned long seconds;
  FAR char *end;

  if (argc == 2)
    {
      errno = 0;
      seconds = strtoul(argv[1], &end, 10);

      if (end != argv[1] && *end == '\0' && errno == 0)
        {
          sleep(seconds);
          return EXIT_SUCCESS;
        }
    }

  fprintf(stderr, "Usage: sleep <seconds>\n");
  return EXIT_FAILURE;
}
