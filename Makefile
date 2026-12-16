# ----------------------------------------------------------------------------
# Company    : SLAC National Accelerator Laboratory
# ----------------------------------------------------------------------------
# Description:
#     Makefile for building drivers, applications, and RCE modules.
#     This Makefile provides targets for compiling applications (app),
#     drivers, and RCE modules for specific architectures and kernel versions.
# ----------------------------------------------------------------------------
# This file is part of the aes_stream_drivers package. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the aes_stream_drivers package, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
# ----------------------------------------------------------------------------

# Set the path to the Makefile's directory
MAKE_HOME := $(shell dirname $(realpath $(lastword $(MAKEFILE_LIST))))

# Default architecture
ARCH ?= arm

# Discover the local kernel versions
ifeq ($(LOC_VERS),)
LOC_VERS := $(wildcard /lib/modules/*/build/Makefile)
LOC_VERS := $(patsubst %/,%,$(dir $(LOC_VERS)))
LOC_VERS := $(patsubst %/,%,$(dir $(LOC_VERS)))
LOC_VERS := $(notdir $(LOC_VERS))
endif

# RCE kernel trees to build against with `make rce`. The RCE modules require
# Linux 5.0 or newer (minimum raised in the 8.0.0 release); the 4.x trees that
# used to be listed here are no longer supported. Pass the trees explicitly:
#    make rce RCE_DIRS="/path/to/linux-xlnx-5.x [/path/to/another]"
RCE_DIRS ?=

# Default target: Display the available build options
all:
	@echo "Available targets: app driver emulator gpu_stub driver_gpu pgpcard rce"

# Build applications
app:
	@echo "Building applications..."
	@make -C $(MAKE_HOME)/rce_stream/app clean
	@make -C $(MAKE_HOME)/rce_stream/app
	@make -C $(MAKE_HOME)/data_dev/app clean
	@make -C $(MAKE_HOME)/data_dev/app

# Build drivers for each discovered kernel version
driver:
	@echo "Building drivers for all kernel versions..."
	@mkdir -p $(MAKE_HOME)/install
	@failed=""; $(foreach ver,$(LOC_VERS), \
		mkdir -p $(MAKE_HOME)/install/$(ver) && \
		$(MAKE) -C $(MAKE_HOME)/data_dev/driver KVER=$(ver) clean && \
		$(MAKE) -C $(MAKE_HOME)/data_dev/driver KVER=$(ver) && \
		scp $(MAKE_HOME)/data_dev/driver/*.ko $(MAKE_HOME)/install/$(ver) || \
		failed="$$failed $(ver)"; \
	) \
	if [ -n "$$failed" ]; then echo "ERROR: datadev driver build failed for:$$failed" >&2; exit 1; fi

# Build emulator module for each discovered kernel version
emulator:
	@echo "Building emulator module..."
	@failed=""; $(foreach ver,$(LOC_VERS), \
		$(MAKE) -C $(MAKE_HOME)/emulator/driver KVER=$(ver) clean && \
		$(MAKE) -C $(MAKE_HOME)/emulator/driver KVER=$(ver) || \
		failed="$$failed $(ver)"; \
	) \
	if [ -n "$$failed" ]; then echo "ERROR: emulator build failed for:$$failed" >&2; exit 1; fi

# Build nvidia_p2p_stub module for each discovered kernel version
gpu_stub:
	@echo "Building nvidia_p2p_stub module..."
	@failed=""; $(foreach ver,$(LOC_VERS), \
		$(MAKE) -C $(MAKE_HOME)/emulator/gpu_stub KVER=$(ver) clean && \
		$(MAKE) -C $(MAKE_HOME)/emulator/gpu_stub KVER=$(ver) || \
		failed="$$failed $(ver)"; \
	) \
	if [ -n "$$failed" ]; then echo "ERROR: nvidia_p2p_stub build failed for:$$failed" >&2; exit 1; fi

# Build datadev driver with DATA_GPU=1 using nvidia_p2p_stub as NVIDIA_DRIVERS
driver_gpu: gpu_stub
	@echo "Building datadev driver with GPU support..."
	@mkdir -p $(MAKE_HOME)/install
	@failed=""; $(foreach ver,$(LOC_VERS), \
		mkdir -p $(MAKE_HOME)/install/$(ver) && \
		$(MAKE) -C $(MAKE_HOME)/data_dev/driver KVER=$(ver) clean && \
		$(MAKE) -C $(MAKE_HOME)/data_dev/driver KVER=$(ver) NVIDIA_DRIVERS=$(MAKE_HOME)/emulator/gpu_stub && \
		scp $(MAKE_HOME)/data_dev/driver/*.ko $(MAKE_HOME)/install/$(ver) || \
		failed="$$failed $(ver)"; \
	) \
	if [ -n "$$failed" ]; then echo "ERROR: datadev GPU driver build failed for:$$failed" >&2; exit 1; fi

# Build the pgpcard driver and applications for each discovered kernel version.
# Serves legacy PGP Gen2 (1a4a:2000) and Gen3 (1a4a:2020) cards. Kept separate
# from the driver target because pgpcard is not part of the datadev product and
# has no GPU or emulator variant.
#
# .PHONY is required for every top-level target: pgpcard/ and emulator/
# directories exist, so without it make treats those targets as up-to-date
# files and silently does nothing.
.PHONY: all app driver emulator gpu_stub driver_gpu pgpcard rce
pgpcard:
	@echo "Building pgpcard driver for all kernel versions..."
	@mkdir -p $(MAKE_HOME)/install
	@failed=""; $(foreach ver,$(LOC_VERS), \
		mkdir -p $(MAKE_HOME)/install/$(ver) && \
		$(MAKE) -C $(MAKE_HOME)/pgpcard/driver KVER=$(ver) clean && \
		$(MAKE) -C $(MAKE_HOME)/pgpcard/driver KVER=$(ver) && \
		scp $(MAKE_HOME)/pgpcard/driver/*.ko $(MAKE_HOME)/install/$(ver) || \
		failed="$$failed $(ver)"; \
	) \
	if [ -n "$$failed" ]; then echo "ERROR: pgpcard driver build failed for:$$failed" >&2; exit 1; fi
	@echo "Building pgpcard applications..."
	@$(MAKE) -C $(MAKE_HOME)/pgpcard/app clean
	@$(MAKE) -C $(MAKE_HOME)/pgpcard/app

# Build RCE modules for specified directories
rce:
	@echo "Building RCE modules..."
	@mkdir -p $(MAKE_HOME)/install
	@failed=""; $(foreach d,$(RCE_DIRS), \
		mkdir -p $(MAKE_HOME)/install/$(shell make -C $(d) -s kernelversion).$(ARCH) && \
		make -C $(MAKE_HOME)/rce_stream/driver KDIR=$(d) clean && \
		make -C $(MAKE_HOME)/rce_stream/driver KDIR=$(d) && \
		scp $(MAKE_HOME)/rce_stream/driver/*.ko $(MAKE_HOME)/install/$(shell make -C $(d) -s kernelversion).$(ARCH)/ && \
		make -C $(MAKE_HOME)/rce_memmap/driver KDIR=$(d) clean && \
		make -C $(MAKE_HOME)/rce_memmap/driver KDIR=$(d) && \
		scp $(MAKE_HOME)/rce_memmap/driver/*.ko $(MAKE_HOME)/install/$(shell make -C $(d) -s kernelversion).$(ARCH)/ || \
		failed="$$failed $(d)"; \
	) \
	if [ -n "$$failed" ]; then echo "ERROR: RCE build failed for:$$failed" >&2; exit 1; fi
