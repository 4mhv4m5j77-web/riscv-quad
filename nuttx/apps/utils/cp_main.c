/****************************************************************************
 * nuttx/apps/utils/cp_main.c
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "utils.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: cp_main
 ****************************************************************************/

int main(int argc, FAR char *argv[])
{
  char from[PATH_MAX];
  char to[PATH_MAX];
  struct stat info;
  bool good;
  int out;
  int in;

  if (argc != 3)
    {
      fprintf(stderr, "Usage: cp <file> <file or directory>\n");
      return EXIT_FAILURE;
    }

  if (!find_paths("cp", argv[1], argv[2], from, to))
    {
      return EXIT_FAILURE;
    }

  in = open(from, O_RDONLY);
  if (in < 0)
    {
      complain("cp", from, errno);
      return EXIT_FAILURE;
    }

  if (fstat(in, &info) == 0 && S_ISDIR(info.st_mode))
    {
      complain("cp", from, EISDIR);
      return EXIT_FAILURE;
    }

  out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (out < 0)
    {
      complain("cp", to, errno);
      return EXIT_FAILURE;
    }

  good = copy_data("cp", in, from, out, to);
  close(out);
  close(in);
  return good ? EXIT_SUCCESS : EXIT_FAILURE;
}
