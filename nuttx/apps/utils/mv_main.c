/****************************************************************************
 * nuttx/apps/utils/mv_main.c
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#include "utils.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: mv_main
 ****************************************************************************/

int main(int argc, FAR char *argv[])
{
  char from[PATH_MAX];
  char to[PATH_MAX];

  if (argc != 3)
    {
      fprintf(stderr, "Usage: mv <name> <new name or directory>\n");
      return EXIT_FAILURE;
    }

  if (!find_paths("mv", argv[1], argv[2], from, to))
    {
      return EXIT_FAILURE;
    }

  if (rename(from, to) < 0)
    {
      complain("mv", to, errno);
      return EXIT_FAILURE;
    }

  return EXIT_SUCCESS;
}
