/****************************************************************************
 * nuttx/apps/utils/utils.h
 *
 * SPDX-License-Identifier: MIT
 *
 ****************************************************************************/

#ifndef __APPS_EXTERNAL_UTILS_UTILS_H
#define __APPS_EXTERNAL_UTILS_UTILS_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <limits.h>
#include <stdbool.h>

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* Say what went wrong, as "cp: name: reason", and return false */

bool complain(FAR const char *program, FAR const char *name, int error);

/* Copy everything from 'in' to 'out'.  Returns false after saying what went
 * wrong.
 */

bool copy_data(FAR const char *program, int in, FAR const char *in_name,
               int out, FAR const char *out_name);

/* Find the full names of 'source' and of what copying or moving it to 'dest'
 * makes: 'dest' itself or, if that is a directory, a file in it.  Returns
 * false after saying why if 'source' does not exist or cannot go there.
 */

bool find_paths(FAR const char *program, FAR const char *source,
                FAR const char *dest, char from[PATH_MAX],
                char to[PATH_MAX]);

#endif /* __APPS_EXTERNAL_UTILS_UTILS_H */
