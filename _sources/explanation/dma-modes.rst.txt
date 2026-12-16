DMA Buffer Modes
================

The datadev driver pre-allocates a fixed pool of DMA buffers at module load time. The allocation
method, and with it the coherency properties of those buffers, is controlled by the ``cfgMode``
module parameter. Understanding the trade-offs between buffer modes is important for tuning latency and
throughput.

The Three Buffer Modes
----------------------

Three constants in ``dma_buffer.h`` define the available modes:

.. code-block:: c

   /* dma_buffer.h */
   #define BUFF_COHERENT  0x1   /* dma_alloc_coherent: CPU-device coherent at all times */
   #define BUFF_STREAM    0x2   /* streaming (non-coherent), cache sync required */
   #define BUFF_ARM_ACP   0x4   /* ARM ACP port: coherent via ACP bus (RCE only) */

**BUFF_COHERENT (cfgMode=1):** Uses ``dma_alloc_coherent``. The kernel ensures CPU caches are
kept coherent with device memory at all times. This is the safest and most portable mode, and is
the default for data_dev. On x86 PCIe systems DMA is cache-coherent in hardware, so coherent
buffers are ordinary cacheable memory and carry little penalty. On non-coherent platforms the
kernel may map them uncached, which slows CPU access to the buffer contents.

**BUFF_STREAM (cfgMode=2):** Uses ``dma_alloc_noncoherent`` on kernel 5.15 and later
(``kmalloc`` + ``dma_map_single`` on older kernels). Memory is cacheable; the driver must
explicitly synchronize the cache around each DMA transfer (``dma_sync_single_for_device``
before DMA, ``dma_sync_single_for_cpu`` after). This can improve throughput
when the CPU processes DMA buffers frequently, but requires correct cache synchronization to
avoid data corruption.

**BUFF_ARM_ACP (cfgMode=4):** Uses the ARM ACP (Accelerator Coherency Port), which provides
hardware cache coherency on certain ARM SoCs (Zynq/RCE). This mode is valid only for the
rce_stream driver. **The data_dev PCIe driver explicitly rejects cfgMode=4**, as described below.

Why cfgMode=4 Is Rejected for data_dev
--------------------------------------

``DataDev_Init`` in ``data_dev_top.c`` validates the mode parameter before registering the driver:

.. code-block:: c

   /* data_dev_top.c */
   if (cfgMode != BUFF_COHERENT && cfgMode != BUFF_STREAM) {
       pr_err("%s: Init: Invalid buffer mode = %i.\n", MOD_NAME, cfgMode);
       return -EINVAL;
   }

The ARM ACP port is a hardware feature of the Xilinx Zynq SoC; it does not exist on x86 PCIe
systems. Passing ``cfgMode=4`` on an x86 ``insmod`` command will cause the module init to
return ``-EINVAL`` and the module load to fail immediately.

Buffer Pool Pre-Allocation
--------------------------

All DMA buffers are allocated during ``insmod`` via ``Dma_Init``. The count is set by
``cfgRxCount`` (receive pool) and ``cfgTxCount`` (transmit pool); the size per buffer is
``cfgSize`` bytes. No dynamic allocation occurs in the data path. This is a deliberate design
choice to eliminate allocation latency and fragmentation in real-time data acquisition scenarios.

Sizing the pool correctly at module load time is therefore important. If ``cfgRxCount`` is too
small for the expected burst rate, buffers will be exhausted and transfers will be dropped.

Buffer State Machine
--------------------

Each buffer is tracked by the ``DmaBuffer`` struct through three ownership fields:
``inHw`` (posted to, or queued for, the DMA engine), ``inQ`` (held in a software queue) and
``userHas`` (the userspace descriptor that holds the buffer index). Their combinations map
onto the counters reported by ``/proc/datadev_N`` and the ``DMA_Get_*Buff*_Count`` ioctls:

- ``inHw=1, inQ=0``: posted to the DMA engine ("Buffers In Hw").
- ``inHw=1, inQ=1``: waiting in the driver's pre-hardware queue for a free descriptor slot
  ("Buffers In Pre-Hw Q").
- ``inHw=0, inQ=1``: in a software queue: the owning descriptor's receive queue for RX
  buffers, the free transmit queue for TX buffers ("Buffers In Rx Queue" / "Buffers In Sw
  Queue").
- ``userHas != NULL``: held by a user process after an index-mode read (RX) or
  ``dmaGetIndex`` (TX) ("Buffers In User").
- all three clear: the buffer is unaccounted for. This is what the
  ``DMA_Get_RxBuffMiss_Count`` / ``DMA_Get_TxBuffMiss_Count`` ioctls report; it is normally
  0 and a nonzero value indicates a leaked or lost buffer.

There is no idle free pool. ``dmaRetIndex`` hands an RX buffer straight back to the hardware
(``retRxBuffer``) and a TX buffer back to the transmit queue. A buffer that stays in the
``userHas`` state (because userspace never called ``dmaRetIndex``) is never recycled. Leaking
buffers this way starves the hardware of RX buffers after ``cfgRxCount`` reads, causing the
driver to stop delivering data to that descriptor.

Zero-Copy Data Path
-------------------

The driver supports a zero-copy userspace interface via ``dmaMapDma``. This call uses ``mmap(2)``
to map each pre-allocated DMA buffer directly into userspace virtual address space, returning an
array of pointers. Subsequent ``dmaWriteIndex`` and ``dmaReadIndex`` calls name buffers by
integer index rather than copying data across the kernel/user boundary.

The zero-copy path is appropriate for high-throughput applications. The simple ``dmaWrite`` and
``dmaRead`` interface copies data through a kernel staging buffer; use the index-based interface
when minimizing CPU overhead matters.

Further Reading
---------------

- Load the driver with a specific cfgMode: :doc:`../how-to/build-and-load`
- AXI stream channel routing and framing: :doc:`axi-stream-protocol`
- DMA API reference: :doc:`../reference/dma-api`
