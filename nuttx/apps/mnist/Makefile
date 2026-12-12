############################################################################
# nuttx/apps/mnist/Makefile
#
# SPDX-License-Identifier: MIT
#
############################################################################

include $(APPDIR)/Make.defs

PROGNAME  = mnist
PRIORITY  = SCHED_PRIORITY_DEFAULT
STACKSIZE = $(CONFIG_MCORE_MNIST_STACKSIZE)
MODULE    = $(CONFIG_MCORE_MNIST)

CSRCS     = mnist_infer.c
MAINSRC   = mnist_main.c

include $(APPDIR)/Application.mk
