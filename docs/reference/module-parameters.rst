Module Parameters: datadev
==========================

The ``datadev`` kernel module accepts parameters at load time via ``insmod``
or persistently via ``/etc/modprobe.d/``.

**Load-time example:**

.. code-block:: console

   $ sudo insmod datadev.ko cfgTxCount=2048 cfgRxCount=2048 cfgSize=262144

**Persistent configuration** (survives reboots when using ``modprobe``):

.. code-block:: console

   # /etc/modprobe.d/datadev.conf
   options datadev cfgTxCount=2048 cfgRxCount=2048 cfgSize=262144

.. note::

   All parameters have permission ``0``, so they are not readable from
   ``/sys/module/datadev/parameters/`` after the module is loaded.
   Use ``/proc/datadev_N`` to inspect the running configuration.

.. list-table::
   :header-rows: 1
   :widths: 28 16 56

   * - Parameter
     - Default
     - Description
   * - ``cfgTxCount``
     - ``1024``
     - Number of TX DMA buffers allocated at module load. Increase for
       high-throughput write workloads at the cost of memory.
   * - ``cfgRxCount``
     - ``1024``
     - Number of RX DMA buffers allocated at module load. Increase for
       high-throughput read workloads at the cost of memory.
   * - ``cfgSize``
     - ``0x20000`` (131072 = 128 kB)
     - Size in bytes of each DMA buffer. Should be a multiple of the page
       size (4096), which ``dmaMapDma()`` requires.
       Larger values reduce ioctl overhead for large transfers;
       smaller values reduce memory waste for small transfers.
   * - ``cfgMode``
     - ``1`` (``BUFF_COHERENT``)
     - DMA buffer allocation mode. Valid values:
       ``1`` = ``BUFF_COHERENT`` (``dma_alloc_coherent``, CPU-coherent, default);
       ``2`` = ``BUFF_STREAM`` (streaming: ``dma_alloc_noncoherent`` on 5.15+,
       ``kmalloc`` + ``dma_map_single`` on older kernels);
       ``4`` = ``BUFF_ARM_ACP`` (ARM ACP path, RCE variants only; rejected by
       ``datadev``).
   * - ``cfgCont``
     - ``1``
     - RX continue enable, written to the DMA write engine's ``contEnable``
       register. ``1`` = a frame larger than ``cfgSize`` continues into further
       buffers, with the ``cont`` flag set on every descriptor but the last (bit 16
       of the flags word, and counted as ``Continue Count`` in
       ``/proc/datadev_*``); ``0`` = the write engine asserts ``overflow`` in the
       descriptor and drops the remainder of the frame. It has no bearing on when
       buffers are returned to the free pool.
   * - ``cfgIrqHold``
     - ``10000``
     - Interrupt coalescing holdoff in hardware clock cycles. Higher values
       reduce interrupt rate at the cost of latency. Set to ``0`` to disable
       coalescing. Valid range is ``0`` to ``65535``: the firmware holdoff
       register is 16 bits wide, so larger values are clamped to ``65535``
       with a warning in the kernel log.
   * - ``cfgIrqDis``
     - ``0``
     - Interrupt disable flag. ``1`` = disable hardware interrupts and use
       polling mode. Use with caution: polling consumes a CPU core. The value
       also selects the CPU that runs the poll worker (``cfgIrqDis=1`` pins it
       to CPU 1, ``cfgIrqDis=3`` to CPU 3).
   * - ``cfgBgThold0``
     - ``0``
     - Buffer group threshold for channel group 0. ``0`` = no threshold enforced.
   * - ``cfgBgThold1``
     - ``0``
     - Buffer group threshold for channel group 1.
   * - ``cfgBgThold2``
     - ``0``
     - Buffer group threshold for channel group 2.
   * - ``cfgBgThold3``
     - ``0``
     - Buffer group threshold for channel group 3.
   * - ``cfgBgThold4``
     - ``0``
     - Buffer group threshold for channel group 4.
   * - ``cfgBgThold5``
     - ``0``
     - Buffer group threshold for channel group 5.
   * - ``cfgBgThold6``
     - ``0``
     - Buffer group threshold for channel group 6.
   * - ``cfgBgThold7``
     - ``0``
     - Buffer group threshold for channel group 7.
   * - ``cfgDevName``
     - ``0``
     - Device naming scheme. ``0`` = sequential (``datadev_0``, ``datadev_1``, ...);
       any nonzero value = PCI bus-number-based naming
       (``datadev_1a``, ``datadev_1b``, ...). Use nonzero when probe order is
       non-deterministic and stable names are required.
   * - ``cfgTimeout``
     - ``0xFFFF`` (65535)
     - Internal DMA transfer timeout duration in hardware clock cycles.
       Transfers that exceed this duration are aborted and flagged as errors.
   * - ``cfgDebug``
     - ``0``
     - Enables very verbose kernel log output. ``1`` = verbose (use only for
       debugging, since it generates a large log volume under load).
