CI Pipeline and Test Coverage
=============================

The aes-stream-drivers CI pipeline validates every push across six Linux
distributions, two driver configurations (CPU and GPU), and multiple test
dimensions. The pipeline runs on GitHub Actions using the ``ubuntu-24.04``
runner with its ``6.17.0-xxxx-azure`` kernel, and can be reproduced locally
using KVM virtual machines.


Pipeline Phases
---------------

The CI pipeline (``ci_pipeline.yml``) executes the following phases. Each
phase gates the next, except that Phases 3 and 3b run in parallel once
Phase 2 passes:

.. list-table::
   :header-rows: 1
   :widths: 8 22 70

   * - Phase
     - Name
     - Description
   * - 1
     - Documentation & Linting
     - Sphinx + Doxygen doc build, trailing-whitespace and tab check,
       cpplint C/C++ lint
   * - 2
     - CPU Testing
     - Build and test the CPU-only driver across 6 distros in parallel
   * - 3
     - GPU Testing
     - Build and test the GPU driver (with emulator + p2p stub) across
       6 distros in parallel
   * - 3b
     - pgpcard Testing
     - Build the legacy pgpcard driver and its applications, check
       application argument parsing, and load/unload the module across 6
       distros (no traffic tests, since CI has no PGP card)
   * - 4
     - Release Generation
     - Creates GitHub Release artifacts (tags only)
   * - 5
     - DKMS Package Generation
     - Builds ``datadev-dkms-*.tar.gz`` and ``datadev-gpu-dkms-*.tar.gz``
       DKMS tarballs (tags only)
   * - 6
     - Distribution Packages
     - Builds installable DKMS ``.deb`` (Ubuntu 22.04/24.04/26.04) and ``.rpm``
       (Rocky Linux 9) packages for both variants (tags only)


Distribution Matrix
-------------------

Both Phase 2 (CPU) and Phase 3 (GPU) run against six container images.
Each container runs ``--privileged`` with the host kernel's ``/lib/modules``
and ``/usr/src`` bind-mounted, so ``insmod`` loads against the live Azure
kernel regardless of the userspace distribution.

.. list-table::
   :header-rows: 1
   :widths: 22 12 12 54

   * - Distribution
     - CPU Load Test
     - GPU Load Test
     - Purpose
   * - ``ubuntu:24.04``
     - Yes
     - Yes
     - Primary platform; matches the GitHub Actions runner
   * - ``ubuntu:26.04``
     - Yes
     - Yes
     - Newest Ubuntu LTS; newer glibc and uutils coreutils userspace
   * - ``ubuntu:22.04``
     - No (build-only)
     - No (build-only)
     - Oldest supported LTS (EOL May 2027); builds against its own 5.15
       headers, since it has no gcc-13 to match the runner kernel
   * - ``rockylinux:9``
     - Yes
     - Yes
     - RHEL 9 family; dnf package manager, different header layout
   * - ``debian:experimental``
     - Yes
     - Yes
     - Bleeding-edge packages; catches API deprecations early
   * - ``fedora:rawhide``
     - Yes
     - Yes
     - Rawhide gcc/glibc; most aggressive compiler warnings

Every cell except ``ubuntu:22.04`` runs the build + load + test + unload
sequence in both phases; ``ubuntu:22.04`` is build-only. All cells finish
with a DKMS smoke test. Load/test is gated at runtime on
``CI_HOST_MATCH=1`` (container has the running host's kernel headers,
either via bind-mount or package install). The DKMS step runs on every
cell regardless of that gate, but it is a smoke test only
(``test-dkms-cpu-smoke.sh`` / ``test-dkms-gpu-smoke.sh``): build the
tarball, ``dkms ldtarball``, confirm the package shows as ``added`` in
``dkms status``, then ``dkms remove``. It does not run ``dkms build`` or
``dkms install``, which need kernel headers matching the running kernel.
The full install/remove cycle (``test-dkms-cpu.sh`` /
``test-dkms-gpu.sh``) is exercised only by the local KVM harness; see
`Local CI Testing`_ below.


Phase 2: CPU Test Coverage
--------------------------

Each CPU load-test cell executes the following sequence after building
the emulator, datadev driver, and test applications. The build step
(``build-cpu.sh``) also compiles ``emulator/driver/src/prbs.c`` as a
userspace binary against ``emulator/driver/tests/kernel_shim/`` and runs
``make -C emulator/driver/tests test``, which fails the build if the
emulator PRBS and ``common/app_lib/PrbsData.cpp`` ever disagree
byte-for-byte. This gate needs no kernel headers, so it runs in every cell
including those that skip the load/test steps.

The build step also compiles the driver once with ``-Wtype-limits``
(``type-limits-gate.sh``) and fails on any such warning located in this
repository's sources; the same warning from kernel headers is ignored.
Kbuild disables it by default, which hides comparisons that can never be
true, such as an unsigned value tested against ``< 0``. ``build-gpu.sh``
and ``build-pgp.sh`` apply the same gate to the GPU build and to pgpcard.

**Module loading** (``load-modules-cpu.sh``):

1. ``insmod nvidia_p2p_stub.ko``
2. ``insmod datadev_emulator.ko``
3. ``insmod datadev.ko cfgTxCount=64 cfgRxCount=64 cfgSize=65536 cfgDebug=1 cfgMode=2``
4. Verify ``/dev/datadev_0`` and ``/proc/datadev_0`` exist

The baseline load uses ``cfgMode=2`` (BUFF_STREAM), so Tests 1 and 2
below run against streaming DMA buffers. Test 3 reloads the module
without ``cfgMode`` and therefore runs with the driver default,
``cfgMode=1`` (BUFF_COHERENT).

**Test execution** (``test-cpu.sh``):

.. list-table::
   :header-rows: 1
   :widths: 5 25 70

   * - #
     - Test
     - What it validates
   * - 1
     - DMA loopback (30s)
     - Sustained bidirectional DMA throughput with PRBS integrity;
       random frame size per run (2000 to 20000 bytes)
   * - 2
     - Test suite (15 sub-tests)
     - Ioctl coverage, file operations, error paths, multi-channel
       routing, /proc interface, data integrity, index-based zero-copy,
       tuser flag sweep, TX flags word pass-through, frame size sweep,
       small frames (1-4 byte payload), concurrent opens, bulk-read rate,
       backpressure recovery, IRQ mode sweep
   * - 3
     - Module parameters
     - Reload with custom cfgTxCount=256/cfgRxCount=256/cfgSize=65536,
       verify /proc reflects the new values
   * - 4
     - cfgMode=2 reload
     - Full unload/reload with an explicit ``cfgMode=2`` (same BUFF_STREAM
       mode as the baseline load), run data integrity check (>= 100
       transfers, zero PRBS errors), then reload with ``cfgMode=1``
       (BUFF_COHERENT) before cleanup
   * - 5
     - rmmod after a killed client
     - Start ``dmaLoopTest`` in background, kill it after 3 s, then
       ``rmmod datadev`` and ``rmmod datadev_emulator``; verify neither
       rmmod hangs and the dmesg delta has no oops
   * - 6
     - cfgBgThold reload
     - Reload with ``cfgBgThold0=16 cfgBgThold1=8`` (buffer group
       thresholds), run ``dmaLoopTest`` on channels 0 and 1, verify zero
       PRBS errors and a clean dmesg delta, and assert ``BG Enable : 0x3``
       plus the ``BG 0``/``BG 1`` threshold and count lines in
       ``/proc/datadev_0``
   * - 7
     - Load/unload cycles
     - 3 rapid insmod/rmmod cycles to detect use-after-free races
   * - 8
     - DKMS (smoke)
     - Build DKMS tarball, ``dkms ldtarball``, verify the package is
       registered in ``dkms status``, ``dkms remove``. No ``dkms build``
       or ``dkms install`` in GitHub CI.

**Post-test** (``check-dmesg.sh``):

Baseline-delta dmesg analysis: compares kernel log after the test baseline
marker against known-benign patterns. Fails on any ``oops``, ``panic``,
``BUG:``, or ``WARNING:`` in the driver-induced delta.


Phase 3: GPU Test Coverage
--------------------------

Each GPU load-test cell runs only the GPU-specific tests below, followed by
the GPU-stack load/unload cycles; general DMA, ioctl, /proc, and module
lifecycle coverage comes from the CPU phase (``test-cpu.sh``):

**Module loading** (``load-modules-gpu.sh``):

1. ``insmod nvidia_p2p_stub.ko``
2. Create ``/dev/nvidia_p2p_stub_mem`` miscdevice node
3. ``insmod datadev_emulator.ko``
4. ``insmod datadev.ko`` (GPU build with ``NVIDIA_DRIVERS`` path)

**GPU tests** (``test-gpu.sh``):

.. list-table::
   :header-rows: 1
   :widths: 5 25 70

   * - #
     - Test
     - What it validates
   * - 1
     - Stub mmap smoke
     - ``emulator/driver/tests/stub_mmap_test`` (built by ``build-gpu.sh``)
       opens ``/dev/nvidia_p2p_stub_mem``, reserves a 64 KiB buffer via
       ``STUB_RESERVE_BUF``, maps it with ``mmap()`` and verifies a
       write/readback pattern; the smallest check that the stub's userspace
       surface works before the ioctl and loopback tests depend on it
   * - 2
     - GPU ioctl test
     - 7 of the 9 GPU ioctls: ``GPU_Is_Gpu_Async_Supp`` (returns 1),
       ``GPU_Get_Gpu_Async_Ver``, ``GPU_Get_Max_Buffers``,
       ``GPU_Add_Nvidia_Memory``, ``GPU_Set_Write_Enable``,
       ``GPU_Set_Write_Enable_Bulk``, ``GPU_Rem_Nvidia_Memory``
       (``GPU_Enable_Tx`` and ``GPU_Enable_Rx`` are not covered)
   * - 3
     - GPU proc interface
     - Validates GPU-specific fields in ``/proc/datadev_0``
   * - 4
     - GPU DMA loopback
     - ``rdmaTestEmu`` sweep + 10k-frame soak + ``dmaGpuToggleTest``
       (enable-toggle and max-buffers 4→2 mid-stream), all through the
       emulator's GPU Async V5 engine
   * - 5
     - GPU DKMS (smoke)
     - Same ``dkms ldtarball`` / ``dkms status`` / ``dkms remove`` smoke
       test for the GPU tarball


Emulator Architecture
---------------------

All CI testing runs against the ``datadev_emulator`` kernel module, which
creates a virtual PCI device that the real ``datadev`` driver can probe
without physical FPGA hardware. This enables full end-to-end DMA testing
in any environment with a Linux kernel.

.. code-block:: text

   User Space          Kernel Space
   ──────────         ──────────────────────────────────────────
   dmaLoopTest   ──>  datadev.ko  ──>  DMA ring  ──>  datadev_emulator.ko
       ^                                                    |
       |                                                    | memcpy loopback
       +──────────────────────  DMA ring  <─────────────────+

The emulator provides:

- **Virtual PCI host bridge** with BAR0 register space
- **DMA engine** that captures TX descriptors from the read ring,
  ``memcpy``-loops the payload into an RX buffer, and writes RX completion
  descriptors to the write ring
- **PRBS generator** for data integrity seeding
- **GPU Async V5** register interface for GPU DMA testing
- **Virtual IRQ** (``virq``) for interrupt-driven processing

The emulator is hard-wired to 128-bit descriptor mode
(``Desc128En=1``) and handles the full ``AxisG2`` descriptor format
including fuser, luser, continuation, and multi-destination routing.
64-bit descriptor mode is **not** emulated and is not a supported
configuration for this project.

The ``enableVer`` register (BAR0 + ``0x0000``) mirrors the
``AxiStreamDmaV2Desc`` VHDL field layout:

.. list-table::
   :header-rows: 1
   :widths: 15 15 70

   * - Bits
     - Field
     - Access
   * - ``0``
     - ``enable``
     - R/W, toggled by ``AxisG2_Enable`` / ``AxisG2_Clear``
   * - ``15:8``
     - ``enableCnt``
     - R/O, counts 0→1 transitions of ``enable`` (driver load count)
   * - ``16``
     - ``Desc128En``
     - R/O constant, always ``1``
   * - ``31:24``
     - ``version``
     - R/O constant

Because BAR0 is backed by ordinary RAM, a naïve ``writel(0x0,
enableVer)`` from the driver's ``AxisG2_Clear`` path would zero the R/O
fields and make the next ``insmod`` read ``Desc128En=0`` / ``version=0``,
silently disabling 128-bit completion processing. The emulator's
DMA poll thread closes this reload hazard by re-asserting the R/O
fields on every cycle (``emu_enforce_enablever_ro()`` in
``dma_engine.c``): it preserves whatever bit 0 the driver just wrote,
increments ``enableCnt`` on a 0→1 edge, and rewrites the word with
``version`` and ``Desc128En`` reasserted. The counter persists for the
lifetime of the emulator module, matching the VHDL's
load-counter semantics across driver reloads.


Emulator GPU Poll Thread
------------------------

The emulator's GPU Async engine is driven by a dedicated kthread
(``emu_gpu_poll`` in ``gpu_engine.c``) that mirrors what the FPGA
``AxiPcieGpuAsyncControl`` FSM does in hardware: it drains the free-list
and read-request slots, writes doorbells into GPU-side buffers, and
bumps ``rxFrameCnt`` / ``txFrameCnt``. Two aspects of how this kthread
is scheduled are load-bearing for CI reliability.

**Tick cadence (** ``emu_gpu_poll_interval_us`` **).** The kthread
paces itself with ``usleep_range`` between ticks. The module parameter
defaults to ``1000`` µs for developer workflow (cheap CPU cost, plenty
of margin for interactive testing). ``scripts/ci/load-modules-gpu.sh``
overrides this to ``100`` µs on every CI insmod so the kthread keeps up
with userspace's per-doorbell 10-second deadline during the 10 k-frame
soak. The param is read on every iteration, so sysfs late-binds without
a module reload.

**Scheduling class (SCHED_FIFO).** After ``kthread_run``, the poll
thread is promoted to ``SCHED_FIFO(1)`` via ``sched_set_fifo_low()``.
The test binary (``rdmaTestEmu``) busy-spins on a volatile doorbell
word in userspace; on a 2-vCPU Azure runner that spin can peg the CFS
share and defer the kthread's ``usleep_range`` wakeup for many seconds.
``SCHED_FIFO`` real-time tasks preempt CFS, so the wakeup is honored
promptly regardless of how much time userspace is burning. Priority 1
("fifo_low") is low enough that the kernel's own critical RT tasks
still outrank it. The ``usleep_range`` inside the loop remains; it is
the CPU-relief valve that keeps the kthread from pinning a core.

Both mechanisms matter. Without the tighter poll interval, a cold CFS
wakeup can drift several hundred microseconds between ticks and never
catch up to the soak's throughput. Without ``SCHED_FIFO``, a contended
vCPU lets that drift balloon into the 10-second doorbell budget.
Together they keep the soak green across all five CI distributions
including fedora:rawhide and ubuntu:22.04, which were previously
intermittently failing with ``rdmaTestEmu: rx doorbell timeout`` on
the GHA runner's nested-KVM scheduler.


DKMS Packaging
--------------

The pipeline produces two DKMS tarballs for distribution:

- ``datadev-dkms-<version>.tar.gz``: CPU-only driver (no NVIDIA dependency)
- ``datadev-gpu-dkms-<version>.tar.gz``: GPU driver (requires NVIDIA kernel modules)

In GitHub CI both are smoke tested via ``dkms ldtarball`` / ``dkms status`` /
``dkms remove`` on every distro cell. The full ``dkms install`` / ``dkms remove``
cycle (``scripts/ci/test-dkms-cpu.sh``, ``scripts/ci/test-dkms-gpu.sh``) runs
only in the local KVM harness. On tagged releases, the tarballs are uploaded to
the GitHub Release page.


Local CI Testing
----------------

The CI pipeline can be reproduced locally using KVM virtual machines. This
is essential for iterating on kernel module changes before pushing to GitHub.

**Single-cell validation** (fastest feedback loop):

.. code-block:: bash

   bash scripts/ci-local/run_cell.sh \
      --container ubuntu:24.04 --load-test 1 --phase cpu

**Full matrix** (sequential, one VM):

.. code-block:: bash

   bash scripts/ci-local/run_matrix.sh --phase cpu
   bash scripts/ci-local/run_matrix.sh --phase gpu

**Parallel matrix** (one VM per cell, requires multi-core host):

.. code-block:: bash

   export AES_CI_PARALLEL_VM_MEMORY=3072
   export AES_CI_PARALLEL_VM_VCPUS=2
   bash scripts/ci-local/run_matrix.sh --phase cpu --parallel
   bash scripts/ci-local/run_matrix.sh --phase gpu --parallel

Each local KVM runs the same Azure kernel family as the GitHub Actions
runner, the same Docker container images, and the same ``scripts/ci/*.sh``
test scripts. Results are directly comparable, with one difference: on
load-test cells the local harness runs the full ``test-dkms-cpu.sh`` /
``test-dkms-gpu.sh`` install/remove cycle after the module tests pass,
where GitHub CI runs only the ``*-smoke.sh`` variants.

See ``scripts/ci-local/AI_LOCAL_CI_TESTING.md`` for the complete local
CI reference, including VM provisioning, virtiofs repo sync, and
diagnostic workflows.


Test Coverage Summary
---------------------

The combined Phase 2 + Phase 3 coverage across all distributions:

.. list-table::
   :header-rows: 1
   :widths: 30 15 55

   * - Category
     - Tests
     - Coverage
   * - DMA data path
     - 5
     - Loopback, throughput, PRBS integrity, small frames, index-based
       zero-copy
   * - Ioctl interface
     - 28
     - 24 DMA + 2 AXIS + 1 AxiVersion + 1 GPU readiness ioctls validated
   * - GPU ioctls
     - 7
     - 7 of 9 GPU async ioctls including memory registration and bulk
       write enable (``GPU_Enable_Tx`` / ``GPU_Enable_Rx`` not covered)
   * - File operations
     - 8
     - open, multi-open, select(read), select(write), mmap, read, ioctl,
       close
   * - Error handling
     - 6
     - Buffer exhaustion, oversized write, invalid index, out-of-range
       destination, partially invalid index batch, zero-length write
   * - Channel routing
     - 3
     - Multi-destination (0, 7, 8), cross-contamination check
   * - IRQ modes
     - 12
     - ``emu_irq_mode`` {intx, msi, msix} sweep (CPU phase). Each mode
       runs cfgIrqHold=1, cfgIrqHold=65535, and polled (cfgIrqDis=1),
       plus a probe-cascade assertion that ``datadev`` selected the
       matching INTx / MSI / MSI-X path. Not run in the GitHub GPU phase
       (``test-gpu.sh``); the local ``tests/vm_inside_gpu.sh`` runner
       invokes ``run_tests.sh`` with ``GPU_ENABLED=1``, which runs the
       single-mode legacy pass
   * - Module lifecycle
     - 4
     - 3 rapid reload cycles, rmmod after a killed client, cfgMode=1/2 transitions
   * - Module parameters
     - 3
     - Custom buffer counts, custom sizes, /proc reflection
   * - Buffer modes
     - 2
     - BUFF_COHERENT (cfgMode=1), BUFF_STREAM (cfgMode=2)
   * - DKMS packaging
     - 2
     - CPU and GPU tarball smoke tests on every distro (``dkms ldtarball``,
       ``dkms status``, ``dkms remove``); the full ``dkms install`` cycle
       runs only in the local KVM harness
   * - GPU DMA loopback
     - 3
     - ``rdmaTestEmu --sweep`` payload sweep, 10000-frame soak at 64 KiB,
       ``dmaGpuToggleTest`` (enable-toggle + maxBuffers 4→2 mid-stream
       reduction). Mirrors the test_gpu_dma_loopback.sh subtest list.
   * - Concurrent access
     - 2
     - Two-process loopback, backpressure/recovery
   * - AXI stream flags
     - 2
     - Two extreme fuser/luser combinations (0x00 + 0xFF, 0xFF + 0x00)
       to catch bit-shifting / masking bugs in axisSetFlags /
       axisGetFuser / axisGetLuser
   * - /proc interface
     - 9
     - Buffer count, size, Desc128En, IRQ, API version, buffer mode,
       GPU fields, buffer states
   * - Documentation
     - 3
     - Sphinx build, Doxygen XML, HTML output validation
   * - Code quality
     - 3
     - Trailing whitespace, tab detection, cpplint

**Total: ~95 individual test checks across 6 distributions x 2 test phases = 12 CI cells,
plus 6 pgpcard build/argument-parsing/load cells in Phase 3b.**
