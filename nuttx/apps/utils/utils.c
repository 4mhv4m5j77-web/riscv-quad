/****************************************************************************
 * nuttx/apps/utils/utils.c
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <nuttx/lib/lib.h>

#include "utils.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: complain
 ****************************************************************************/

bool complain(FAR const char *program, FAR const char *name, int error)
{
  fprintf(stderr, "%s: %s: %s\n", program, name, strerror(error));
  return false;
}

/****************************************************************************
 * Name: copy_data
 ****************************************************************************/

bool copy_data(FAR const char *program, int in, FAR const char *in_name,
               int out, FAR const char *out_name)
{
  char buffer[512];
  ssize_t nread;

  while ((nread = read(in, buffer, sizeof(buffer))) > 0)
    {
      ssize_t done = 0;

      while (done < nread)
        {
          ssize_t n = write(out, buffer + done, nread - done);

          if (n < 0)
            {
              return complain(program, out_name, errno);
            }

          done += n;
        }
    }

  return nread == 0 || complain(program, in_name, errno);
}

/****************************************************************************
 * Name: find_paths
 ****************************************************************************/

bool find_paths(FAR const char *program, FAR const char *source,
                FAR const char *dest, char from[PATH_MAX],
                char to[PATH_MAX])
{
  struct stat info;
  size_t len;

  /* The full names, without "." and ".."; they need not exist */

  if (lib_realpath(source, from, true) == NULL ||
      stat(from, &info) < 0)
    {
      return complain(program, source, errno);
    }

  if (lib_realpath(dest, to, true) == NULL)
    {
      return complain(program, dest, errno);
    }

  /* Into a directory means under the same name there */

  if (stat(to, &info) == 0 && S_ISDIR(info.st_mode))
    {
      if (strcmp(to, "/") == 0)
        {
          to[0] = '\0';
        }

      if (strlcat(to, strrchr(from, '/'), PATH_MAX) >= PATH_MAX)
        {
          return complain(program, dest, ENAMETOOLONG);
        }

      if (stat(to, &info) == 0 && S_ISDIR(info.st_mode))
        {
          return complain(program, to, EISDIR);
        }
    }

  /* Without links, two names are one file only if they are the same name */

  if (strcmp(from, to) == 0)
    {
      fprintf(stderr, "%s: %s: that is the same file\n", program, from);
      return false;
    }

  len = strlen(from);
  if (strncmp(from, to, len) == 0 && to[len] == '/')
    {
      fprintf(stderr, "%s: %s: that is inside %s\n", program, to, from);
      return false;
    }

  return true;
}
