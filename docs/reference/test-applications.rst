Test Applications
=================

The ``data_dev/app/`` directory contains C++ test applications that exercise
the ``datadev`` kernel driver through its user-space API. These applications
form the verification backbone of the CI pipeline: every push to the
repository runs the full suite across five Linux distributions on real
kernel modules loaded against the emulator.

All applications link against ``include/DmaDriver.h``, ``include/AxisDriver.h``,
and the PRBS library (``common/app_lib/PrbsData.cpp``). They are built by
``make -C data_dev/app`` and placed in ``data_dev/app/bin/``.


DMA Loopback and Throughput
---------------------------

dmaLoopTest
^^^^^^^^^^^

Continuous DMA loopback with PRBS data integrity verification. A write
thread sends frames through the driver, the emulator ``memcpy``-loops them
back, and a read thread validates every byte against the expected PRBS
sequence.

.. code-block:: text

   Usage: dmaLoopTest [-p <device>] [-m <dest,...>] [-s <size>] [-d] [-i]
                      [-f <fuser>] [-l <luser>] [-t <pause_us>] [-r <txDis>]

   -p   Device path (default: /dev/datadev_0)
   -m   Comma-separated list of destination channels (default: 0)
   -s   Frame size in bytes (default: 10000)
   -d   Disable PRBS checking
   -i   Enable index-based zero-copy mode
   -f   First-user flag (hex, written to fuser field; default: 0x2)
   -l   Last-user flag (hex, written to luser field; default: 0x0)
   -t   TX inter-frame pause in microseconds (default: 0)
   -r   Nonzero disables TX (receive-only mode)

Each option also has a long form (``--path``, ``--dest``, ``--size``,
``--prbsdis``, ``--indexen``, ``--fuser``, ``--luser``, ``--time``,
``--txdis``).

Reports per-second statistics: TxCount, RxCount, TxRate, RxRate, PrbErr.
Used by CI in two modes: 30-second sustained throughput (Test 1) and
60-second data integrity check (``test_data_integrity.sh``).

dmaRate
^^^^^^^

Single-threaded bulk-read DMA throughput benchmark. Measures raw transfer
rate with configurable iteration count.

.. code-block:: text

   Usage: dmaRate [-p <device>] [-c <count>]

   -p   Device path (default: /dev/datadev_0)
   -c   Number of iterations (default: 10000000)


Ioctl and File Operations
-------------------------

dmaIoctlTest
^^^^^^^^^^^^

Exercises all 28 ioctl commands (24 DMA from ``DmaDriver.h``, 2 AXIS from
``AxisDriver.h``, 1 AxiVersion from ``AxiVersion.h``, 1 GPU readiness from
``GpuAsync.h``), validating return values and argument semantics. Checks 1-27
below span 28 ioctls because check 5 exercises both ``DMA_Get_Index`` and
``DMA_Ret_Index`` in one round-trip. Checks 28-29 are negative cases for the
register ioctls: addresses that the driver must reject on every card.

.. code-block:: text

   Usage: dmaIoctlTest -p <device>

Tests each ioctl in the following order:

.. list-table::
   :header-rows: 1
   :widths: 5 30 65

   * - #
     - Ioctl
     - Validation
   * - 1
     - ``DMA_Get_Buff_Count``
     - Returns > 0
   * - 2
     - ``DMA_Get_Buff_Size``
     - Returns > 0
   * - 3
     - ``DMA_Set_Debug``
     - Returns 0
   * - 4
     - ``DMA_Set_Mask``
     - Returns 0
   * - 5
     - ``DMA_Get_Index`` + ``DMA_Ret_Index``
     - Obtains an index (>= 0), then returns it (0)
   * - 6
     - ``DMA_Read_Ready``
     - Returns 0 or 1
   * - 7
     - ``DMA_Set_MaskBytes``
     - Returns 0
   * - 8
     - ``DMA_Get_Version``
     - Returns 0x6 (API version)
   * - 9
     - ``DMA_Write_Register``
     - Returns 0
   * - 10
     - ``DMA_Read_Register``
     - Returns >= 0
   * - 11-22
     - Buffer counters (RX/TX totals, then TX/RX in User/HW/PreHWQ/SWQ/Miss)
     - Each returns >= 0
   * - 23
     - ``DMA_Get_GITV``
     - Returns non-empty string
   * - 24
     - ``AXIS_Read_Ack``
     - Void return, no crash
   * - 25
     - ``AXIS_Write_ReqMissed``
     - Returns >= 0
   * - 26
     - ``AVER_Get``
     - Returns 0, firmware version non-zero
   * - 27
     - ``GPU_Is_Gpu_Async_Supp``
     - Returns 0 (CPU) or 1 (GPU)
   * - 28
     - ``DMA_Read_Register``
     - Returns < 0 for ``0x01000000``, the first address past the 16 MB BAR0
       window
   * - 29
     - ``DMA_Read_Register`` + ``DMA_Write_Register``
     - Each returns < 0 for ``DMA_BAR2_ADDR_OFFSET + 2``, an unaligned address
       in the BAR2 window

dmaFileOpsTest
^^^^^^^^^^^^^^

Validates the driver's ``file_operations`` implementation: open, close,
multiple concurrent opens, ``select()`` read/write readiness, ``mmap`` for
DMA buffer access, and ``read()`` with no pending data.

.. code-block:: text

   Usage: dmaFileOpsTest -p <device>

Tests: open, multiple open, select(read), select(write), dmaMapDma,
dmaUnMapDma, read(no-data), ioctl(DMA_Get_Buff_Size), close.


Error Path Testing
------------------

dmaErrorTest
^^^^^^^^^^^^

Validates driver behavior under error conditions: buffer pool exhaustion,
oversized write rejection, invalid buffer index handling, out-of-range
destination rejection, and a batch index return that ends in an invalid index.

.. code-block:: text

   Usage: dmaErrorTest -p <device>

Tests:

1. **Buffer exhaustion**: holds all TX buffers, verifies ``dmaGetIndex``
   returns -1 when the pool is empty and ``DMA_Get_TxBuffinUser_Count``
   matches the held count.
2. **Oversized write**: attempts a write larger than ``cfgSize``, expects
   rejection.
3. **Invalid index**: returns an out-of-range buffer index, expects
   rejection.
4. **Out-of-range destination**: writes to dest 4096 (one past the
   destination mask), expects rejection.
5. **Partially invalid index batch**: holds a few loopback frames by index,
   returns them in one ``dmaRetIndexes`` call that ends with an out-of-range
   index, expects rejection and an unchanged ``DMA_Get_RxBuffMiss_Count``.
6. **Zero-length write**: writes a 0-byte frame, then a normal frame, and
   expects the normal frame to loop back (the TX engine must not stall on the
   zero-length descriptor).

dmaSmallFrameTest
^^^^^^^^^^^^^^^^^

Sweep test for small frame sizes. Verifies that the DMA engine correctly
handles frames from a configurable minimum up to a maximum size, catching
alignment and boundary issues.

.. code-block:: text

   Usage: dmaSmallFrameTest [-p <device>] [-c <count>] [-n <min>] [-x <max>]

   -p   Device path (default: /dev/datadev_0)
   -c   Frames per size step (default: 100)
   -n   Minimum frame size in bytes (default: 1)
   -x   Maximum frame size in bytes (default: 4)


GPU-Specific Testing
--------------------

These applications require the ``nvidia_p2p_stub`` and ``datadev_emulator``
modules loaded before ``datadev`` (GPU build). See the Phase 3 module loading
steps in :doc:`/explanation/ci-pipeline` for the full load sequence.

dmaGpuIoctlTest
^^^^^^^^^^^^^^^

Exercises seven of the nine GPU ioctl commands defined in ``GpuAsync.h``
(``GPU_Enable_Tx`` and ``GPU_Enable_Rx`` are not covered), validating GPU
async support detection, version queries, and buffer management.

.. code-block:: text

   Usage: dmaGpuIoctlTest -p <device>

Tests: ``GPU_Is_Gpu_Async_Supp``, ``GPU_Get_Gpu_Async_Ver``,
``GPU_Get_Max_Buffers``, ``GPU_Add_Nvidia_Memory``,
``GPU_Set_Write_Enable``, ``GPU_Set_Write_Enable_Bulk``,
``GPU_Rem_Nvidia_Memory``.

Also arms the stub's ``fail_dma_map`` module parameter
(``/sys/module/nvidia_p2p_stub/parameters/fail_dma_map``) to force one
``nvidia_p2p_dma_map_pages`` failure and checks that ``GPU_Add_Nvidia_Memory``
returns an error without programming a buffer address register.

rdmaTestEmu
^^^^^^^^^^^

End-to-end GPUDirect RDMA loopback test using the emulator. A CUDA-free
C++11 port that allocates GPU-like memory via ``nvidia_p2p_stub``, registers
it with the driver, and performs DMA loopback transfers through the
emulator's GPU async V5 engine.

.. code-block:: text

   Usage: rdmaTestEmu [-d <device>] [-b <buffers>] [-s <size>]
                      [-c <count>] [-v] [--sweep]

   -d   Device path (default: /dev/datadev_0)
   -b   Number of GPU buffers (default: gpuGetMaxBuffers(fd))
   -s   Frame size in bytes (default: 65536)
   -c   Number of frames (default: 100)
   -v   Verbose output (repeat for more)
   --sweep  Run -c frames at each payload size in {65536, 131072, 524288,
            1048576}; the first failure aborts

dmaGpuToggleTest
^^^^^^^^^^^^^^^^

Mid-stream state-transition test for the emulator's GPU async data path.
Five subtests: (1) disable TX/RX mid-run and verify the frame counters settle
at zero, (2) verify that a read request parked on a slot before the disable is
dropped and does not fire after re-enable, (3) re-enable and verify PRBS-clean
frames, (4) reduce the active buffer count from 4 to 2 while traffic flows and
verify no dmesg warnings or PRBS mismatches, then (5) register a single 64 KiB
write buffer without overriding ``RemoteWriteMaxSize`` and verify the emulator's
RX fill stays inside the buffer (guard bytes past the registered window are
checked from userspace).

.. code-block:: text

   Usage: dmaGpuToggleTest -p <device>


Shell-Based Test Harness
------------------------

The ``tests/`` directory contains shell scripts that compose the C++
applications into higher-level integration tests. Most scripts are invoked
during CI, either directly by ``scripts/ci/test-cpu.sh`` /
``scripts/ci/test-gpu.sh`` or through the ``run_tests.sh`` master runner.
Two scripts have no CI caller and are manual-only: ``test_gpu_ioctls.sh``
(CI runs the ``dmaGpuIoctlTest`` binary directly instead) and
``test_reload_segfault.sh``.

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Script
     - Coverage
   * - ``run_tests.sh``
     - Master test runner: ioctl, file-ops, error-paths, multichannel, proc,
       data-integrity, idx-loopback, tuser-sweep, tx-flags, frame-sizes,
       small-frames, concurrent-open, dma-rate, backpressure, irq-modes
   * - ``test_data_integrity.sh``
     - Runs ``dmaLoopTest`` for 60s, requires >= 100 transfers with zero
       PRBS mismatches
   * - ``test_multichannel.sh``
     - Simultaneous loopback on destinations 0, 7, and 8; verifies no
       cross-channel contamination
   * - ``test_backpressure.sh``
     - Saturates TX buffers then verifies recovery and correct dmesg state
   * - ``test_irq_modes.sh``
     - Sweeps the emulator's ``emu_irq_mode`` (``intx`` / ``msi`` /
       ``msix``). For each mode it reloads ``datadev`` across
       ``cfgIrqHold`` (1, 100000) and polled mode, verifies loopback +
       PRBS integrity, then asserts that ``datadev``'s probe-time
       ``pci_alloc_irq_vectors`` cascade selected the matching interrupt
       type. The ``emu_irq_mode`` sweep is CPU-phase only; the GPU phase
       and emulator-less hosts run the legacy single-mode pass
   * - ``test_concurrent_open.sh``
     - Two ``dmaLoopTest`` instances on different destinations simultaneously
   * - ``test_idx_loopback.sh``
     - Index-based zero-copy loopback (``dmaLoopTest -i``), then ``dmaRead -i``
       consuming more ``dmaWrite`` frames than ``cfgRxCount`` to check the bulk
       index return path (no RX stall, no "Invalid index posted" in dmesg)
   * - ``test_frame_sizes.sh``
     - ``dmaLoopTest`` at 12 / 4096 / 32768 / 65536 bytes plus oversized
       (``cfgSize+1``) rejection assertion
   * - ``test_tuser_sweep.sh``
     - Two extreme fuser/luser combinations (0x00 + 0xFF, 0xFF + 0x00) via
       ``dmaLoopTest -f/-l`` to catch bit-shifting / masking bugs in
       axisSetFlags / axisGetFuser / axisGetLuser
   * - ``test_tx_flags.sh``
     - ``dmaWrite -f 0x20000`` sends frames with the RX timeout bit
       (flags[17]) set to dest 0 and ``dmaRead -m 0`` must receive every one
       on dest 0; catches ``AxisG2_WriteTx`` leaking flag bits into the TX
       descriptor channel field
   * - ``test_params.sh``
     - Module parameter validation: loads with custom cfgTxCount/cfgRxCount/cfgSize,
       verifies ``/proc/datadev_0`` reflects the new values, then load/unload
       cycles with cfgTxCount=0 and cfgRxCount=0
   * - ``test_proc.sh``
     - Validates ``/proc/datadev_0`` fields: buffer count, buffer size,
       Desc128En, IRQ, API version, buffer mode
   * - ``test_reload_segfault.sh``
     - Reproducer for the NULL-pointer deref in ``dmaAllocBuffers`` that
       fires when ``datadev`` is rebound in ``BUFF_COHERENT`` mode after a
       prior ``BUFF_STREAM`` cycle while the emulator stays loaded
   * - ``test_dma_rate.sh``
     - ``dmaRate`` consuming ``dmaWrite`` loopback frames; asserts at least
       one completed batch and no "attempted to read too many buffers" in
       dmesg (bulk read request clamped to the mapped buffer count)
   * - ``test_small_frames.sh``
     - ``dmaSmallFrameTest`` 1-4 byte payload sweep with random bytes and
       per-frame memcmp; exercises sub-word DMA transfers that PRBS
       validation cannot cover.
   * - ``test_gpu_ioctls.sh``
     - GPU ioctl validation via ``dmaGpuIoctlTest``
   * - ``test_gpu_dma_loopback.sh``
     - GPU DMA loopback: ``rdmaTestEmu --sweep`` payload sweep,
       10000-frame soak at 64 KiB, and ``dmaGpuToggleTest``
       (enable-toggle + maxBuffers 4→2 mid-stream reduction)
   * - ``test_gpu_proc.sh``
     - GPU-specific ``/proc`` field validation

A second, kernel-header-free harness lives in ``emulator/driver/tests/``
and is driven by ``scripts/ci/build-cpu.sh`` and ``build-gpu.sh``:

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Binary
     - Coverage
   * - ``prbs_cross_validate``
     - Compiles ``emulator/driver/src/prbs.c`` against the
       ``kernel_shim/`` headers and links it with ``PrbsData.cpp``; runs
       a 1M-iteration LFSR equivalence loop plus a byte-for-byte frame
       layout comparison. ``make -C emulator/driver/tests test`` exits
       non-zero on any divergence and fails the build step
   * - ``pgp_setmask_test``
     - Compiles ``pgpcard/include/PgpDriver.h`` as a userspace TU with
       ``ioctl()`` redirected to a recording shim and checks the mask value
       ``pgpSetMask()`` passes to ``dmaSetMask()`` for every (lane, VC);
       run by ``make -C emulator/driver/tests test``
   * - ``gpu_async_regs_test``
     - Compile-time checks (``static_assert``) of the version-selecting
       offset macros in ``include/GpuAsyncRegs.h``: V1 layout for
       GpuAsyncCore version 3, V4 layout for versions 4 and 5; built and
       run by ``make -C emulator/driver/tests test``
   * - ``dma_addmask_test``
     - Checks ``dmaAddMaskBytes()`` in ``include/DmaDriver.h``: adding a
       destination twice leaves its bit set without carrying into a
       neighbour, and an out-of-range destination leaves the mask
       unchanged; run by ``make -C emulator/driver/tests test``
   * - ``stub_mmap_test``
     - ``/dev/nvidia_p2p_stub_mem`` reserve + ``mmap()`` + pattern
       readback smoke test; run by ``scripts/ci/test-gpu.sh`` once the
       GPU stack is loaded
