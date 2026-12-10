Cross-Compile for RCE (ARM/Zynq)
================================

This guide covers building the rce_stream and rce_memmap drivers for ARM/Zynq
targets using the Xilinx toolchain.

.. note::

   This guide applies to the **RCE** (ARM/Zynq) drivers. For the native PCIe/x86
   build, see :doc:`build-and-load`.

Prerequisites
-------------

- Xilinx ARM cross-compiler (e.g., ``arm-xilinx-linux-gnueabi-``)
- Xilinx Linux kernel source (``linux-xlnx`` branch matching your BSP version). The RCE
  modules require Linux 5.0 or newer (minimum raised in the 8.0.0 release); 4.x trees are
  not supported and ``rce_top.h`` rejects them at compile time.
- ``make``, ``git``

Build at SLAC (Shortcut)
------------------------

At SLAC, the Xilinx toolchain is pre-installed. Use the top-level make target
and pass the kernel source trees to build against:

.. code-block:: bash

   make rce RCE_DIRS="/path/to/linux-xlnx-5.x"

This builds the rce_stream and rce_memmap drivers against each kernel listed in
``RCE_DIRS``. The trees under ``/sdf/group/faders/tools/xilinx/rce_linux_kernel/``
are all 4.x kernels, which the RCE modules no longer support.

Build Outside SLAC
------------------

ARM/Zynq Target
~~~~~~~~~~~~~~~

.. code-block:: bash

   make -C rce_stream/driver KDIR=/path/to/xilinx/linux-xlnx
   make -C rce_memmap/driver KDIR=/path/to/xilinx/linux-xlnx

``KDIR`` must point at a Linux 5.0 or newer ``linux-xlnx`` tree (for example a
``xlnx_rebase_v5.15_LTS`` checkout); the driver Makefiles have no default and
stop with an error when it is not set.

x86 Buildroot Target
~~~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   make -C data_dev/driver \
     ARCH=x86_64 \
     CROSS_COMPILE=/path/to/buildroot/host/linux-x86_64/x86_64/usr/bin/x86_64-buildroot-linux-gnu- \
     KERNELDIR=/path/to/buildroot/output/build/linux-4.14.139

Substitute the actual paths to your Xilinx toolchain and kernel source. The
SLAC paths shown in the Makefile are site-specific.

Output Location
---------------

After a successful ``make rce``, the compiled modules are placed in:

.. code-block:: text

   install/<kernel_version>.arm/rcestream.ko
   install/<kernel_version>.arm/rce_memmap.ko

The ``<kernel_version>`` string is determined from the Xilinx kernel source
directory. When invoking ``make -C <driver_dir>`` directly, the ``.ko`` file
stays in that driver directory.
