# ----------------------------------------------------------------------------
# Company    : SLAC National Accelerator Laboratory
# ----------------------------------------------------------------------------
# Description:
# RCE stream driver makefile
# ----------------------------------------------------------------------------
# This file is part of the aes_stream_drivers package. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the aes_stream_drivers package, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
# ----------------------------------------------------------------------------

NAME := rcestream
HOME := $(shell dirname $(realpath $(lastword $(MAKEFILE_LIST))))
COMP ?= arm-xilinx-linux-gnueabi-
ARCH ?= arm
# The RCE modules require Linux 5.0 or newer (minimum raised in the 8.0.0
# release). KDIR must point at a 5.x or newer linux-xlnx source tree; the
# shared SLAC trees under /sdf/group/faders/tools/xilinx/rce_linux_kernel
# are all 4.x and are no longer supported.
KDIR ?=
ifeq ($(strip $(KDIR)),)
$(error KDIR is not set: point it at a Linux 5.0 or newer linux-xlnx source tree)
endif
KVER := $(shell make -C $(KDIR) ARCH=$(ARCH) -s kernelversion).$(ARCH)
SRCS := $(wildcard src/*.c)
OBJS := $(patsubst %.c,%.o,$(SRCS))
GCC  := $(COMP)gcc
TEST := $(shell which $(GCC) 2> /dev/null)

# Trust the worktree even when owned by a different user — required when
# /etc/rc.local rebuilds drivers as root from a tree cloned by an
# unprivileged user. System/global git config is suppressed so a hostile
# core.fsmonitor / pager / credential helper there cannot ride along.
GIT := GIT_CONFIG_SYSTEM=/dev/null GIT_CONFIG_GLOBAL=/dev/null git -c safe.directory='*'

ifndef GITV
	GITT := $(shell cd $(HOME); $(GIT) describe --tags 2>/dev/null)
	ifeq ($(GITT),)
		GITT := $(shell cd $(HOME); $(GIT) rev-parse --short HEAD 2>/dev/null)
	endif
	# Final fallback so -DGITV=\"$(GITV)\" always produces a well-formed
	# string literal when building from a non-git source tree (release
	# tarball / exported source). Without this, both git describe and git
	# rev-parse return empty, GITT stays empty, and GITV becomes either
	# "" or "-dirty" — neither is a valid version token.
	ifeq ($(GITT),)
		GITT := unknown
	endif
	GITD := $(shell cd $(HOME); $(GIT) status --short -uno 2>/dev/null | wc -l)
	GITV := $(if $(filter $(GITD),0),$(GITT),$(GITT)-dirty)
endif

ccflags-y := -I$(HOME)/../../include
ccflags-y += -I$(HOME)/src
ccflags-y += -DDMA_IN_KERNEL=1 -DGITV=\"$(GITV)\"
ccflags-y += -Wformat=0 -Wno-int-to-pointer-cast

$(NAME)-objs := src/dma_buffer.o src/dma_common.o
$(NAME)-objs += src/axis_gen1.o src/axis_gen2.o src/rce_top.o
obj-m        := $(NAME).o

all:
ifdef TEST
	make ARCH=$(ARCH) CROSS_COMPILE=$(COMP) -C $(KDIR) M=$(HOME) modules
else
	@echo "Skipping compile because $(GCC) not found"
endif

clean:
ifdef TEST
	make -C $(KDIR) M=$(HOME) clean
	rm -f $(OBJS)
endif

