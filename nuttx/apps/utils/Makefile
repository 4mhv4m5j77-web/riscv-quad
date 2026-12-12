############################################################################
# nuttx/apps/utils/Makefile
#
# SPDX-License-Identifier: MIT
#
############################################################################

include $(APPDIR)/Make.defs

PROGNAME  = cat cp mv sleep
PRIORITY  = SCHED_PRIORITY_DEFAULT
STACKSIZE = 4096
MODULE    = $(CONFIG_MCORE_UTILS)

CSRCS     = utils.c
MAINSRC   = cat_main.c cp_main.c mv_main.c sleep_main.c

include $(APPDIR)/Application.mk
