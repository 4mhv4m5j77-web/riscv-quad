/****************************************************************************
 * nuttx/apps/utils/cat_main.c
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#include "utils.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: cat_main
 ****************************************************************************/

int main(int argc, FAR char *argv[])
{
  bool good = true;
  int i;

  if (argc < 2)
    {
      good = copy_data("cat", STDIN_FILENO, "standard input",
                       STDOUT_FILENO, "standard output");
    }

  for (i = 1; i < argc; i++)
    {
      int fd = open(argv[i], O_RDONLY);

      if (fd < 0)
        {
          good = complain("cat", argv[i], errno);
          continue;
        }

      good &= copy_data("cat", fd, argv[i], STDOUT_FILENO,
                        "standard output");
      close(fd);
    }

  return good ? EXIT_SUCCESS : EXIT_FAILURE;
}
