/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 *    This module provides an interface for managing GPU tasks asynchronously,
 *    facilitating non-blocking operations and efficient GPU utilization. It
 *    includes functions for initializing the GPU for async operations, queueing
 *    tasks, handling completion callbacks, and cleanup procedures.
 * ----------------------------------------------------------------------------
 * This file is part of the aes_stream_drivers package. It is subject to
 * the license terms in the LICENSE.txt file found in the top-level directory
 * of this distribution and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of the aes_stream_drivers package, including this file, may be
 * copied, modified, propagated, or distributed except according to the terms
 * contained in the LICENSE.txt file.
 * ----------------------------------------------------------------------------
**/

#include <gpu_async.h>
#include <GpuAsync.h>
#include <GpuAsyncRegs.h>
#include <linux/seq_file.h>
#include <linux/signal.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/bug.h>
#include <nv-p2p.h>

/* Update this when you add support for a new GpuAsyncCore version! */
#define DATAGPU_MAX_VERSION 5

/**
 * Gpu_Init - Initialize GPU with given offset
 * @dev: pointer to the DmaDevice structure
 * @offset: memory offset for GPU initialization
 *
 * This function allocates memory for GpuData structure, initializes
 * it, and associates it with the given DmaDevice. It sets up
 * the base address for GPU operations and initializes buffer counts.
 */
int32_t Gpu_Init(struct DmaDevice *dev, uint32_t offset) {
   struct GpuData *gpuData;

   uint32_t maxBuffers = 0;
   uint8_t* gpuBase = dev->base + offset;
   uint8_t version = readGpuAsyncReg(gpuBase, &GpuAsyncReg_Version);
   dev->gpuEn = !!version;
   dev->gpuVer = version;

   // GPU not enabled, avoid allocating GPU data */
   if (!dev->gpuEn)
      return 0;

   // warn on unsupported version
   if (version > DATAGPU_MAX_VERSION) {
      dev_err(dev->device, "Gpu_Init: Unsupported GpuAsyncCore version: %d. Max supported is version %d\n",
            version, DATAGPU_MAX_VERSION);
      dev->gpuEn = 0;
      return 0;  // allow fallback to CPU DMA
   }

   // Read the firmware buffer count before allocating any GPU state
   if (version < 4) {
      maxBuffers = readGpuAsyncReg(gpuBase, &GpuAsyncReg_MaxBuffersV1);
   } else {
      maxBuffers = readGpuAsyncReg(gpuBase, &GpuAsyncReg_MaxBuffersV4);
   }

   /* The writeBuffers/readBuffers list[] arrays are statically sized to
    * MAX_GPU_BUFFERS. If firmware reports more than we can hold, Gpu_AddNvidia
    * would index past the array and corrupt kernel memory. Refuse to enable
    * GPU in that case; the device still works via the CPU DMA path. */
   if (maxBuffers > MAX_GPU_BUFFERS) {
      dev_err(dev->device, "Gpu_Init: Firmware reports unsupported buffer count: %u > %d\n",
         maxBuffers, MAX_GPU_BUFFERS);
      dev->gpuEn = 0;
      return 0;  /* allow fallback to CPU DMA */
   }

   // Allocate memory for GPU utility data
   gpuData = (struct GpuData *)kzalloc(sizeof(struct GpuData), GFP_KERNEL);
   if (!gpuData) {
      dev_err(dev->device, "Gpu_Init: Failed to allocate GpuData space of size %ld bytes\n",
         (ulong)(sizeof(struct GpuData)));
      return -ENOMEM;  /* allocation failure aborts probe */
   }

   // Associate GPU utility data with the device
   dev->utilData = gpuData;

   // Initialize GPU base address and buffer counts
   gpuData->base = dev->base + offset;
   gpuData->writeBuffers.count = 0;
   gpuData->readBuffers.count = 0;
   gpuData->offset = offset;
   gpuData->version = version;
   gpuData->maxBuffers = maxBuffers;
   atomic64_set(&gpuData->tgid, 0);

   dev_info(dev->device, "Gpu_Init: Configured for GpuAsyncCore version %d\n", version);
   return 0;
}

/**
 * Gpu_Command - Execute command on GPU.
 * @dev: Pointer to the DmaDevice structure.
 * @cmd: Command to execute.
 * @arg: Argument for the command.
 *
 * This function executes a specified command on the GPU.
 * It supports adding and removing NVIDIA Memory. If the command
 * is not recognized, it logs a warning and returns an error.
 *
 * Return: command-specific value (the buffer count for GPU_Get_Max_Buffers),
 * 0 on success, a negative errno or -1 on error.
 */
int32_t Gpu_Command(struct DmaDevice *dev, uint32_t cmd, uint64_t arg) {
   struct GpuData* data = dev->utilData;

   /* Guard against an uninitialized GPU context. Gpu_Init() can leave the
    * device marked GPU-enabled while utilData stays NULL (e.g. the GpuData
    * allocation failed), so reject commands here instead of dereferencing a
    * NULL pointer in the handlers below. */
   if (unlikely(data == NULL)) {
      BUG();
      return -1;
   }

   switch (cmd) {
      // Add NVIDIA Memory
      case GPU_Add_Nvidia_Memory:
         return Gpu_AddNvidia(dev, arg);

      // Remove NVIDIA Memory
      case GPU_Rem_Nvidia_Memory:
         return Gpu_RemNvidia(dev, arg);

      // Set write enable flag
      case GPU_Set_Write_Enable:
         return Gpu_SetWriteEn(dev, arg);

      // Get the max number of buffers
      case GPU_Get_Max_Buffers:
         return (int32_t)data->maxBuffers;

      // Enable TX operations
      case GPU_Enable_Tx:
         return Gpu_EnableTx(dev, arg);

      // Enable RX operations
      case GPU_Enable_Rx:
         return Gpu_EnableRx(dev, arg);

      // Bulk write enable
      case GPU_Set_Write_Enable_Bulk:
         return Gpu_BulkSetWriteEn(dev, arg);

      default:
         dev_warn(dev->device, "Command: Invalid command=%u\n", cmd);
         return -1;
   }
}

/**
 * Gpu_AddNvidia - Add GPU page-aligned NVIDIA GPU memory to the device
 * @dev: pointer to the DMA device structure
 * @arg: user space argument pointing to GpuNvidiaData structure
 *
 * This function adds NVIDIA GPU memory for DMA operations. It involves
 * copying data from user space, validating it, and setting up DMA mappings
 * through NVIDIA's Peer-to-Peer (P2P) API.
 * GPU memory address and size must both be aligned to GPU page boundaries (64k),
 * to allow for an optimal access pattern.
 *
 * Return: 0 on success, negative error code on failure.
 */
int32_t Gpu_AddNvidia(struct DmaDevice *dev, uint64_t arg) {
   int32_t ret;
   uint32_t x;
   u64     virt_start, dma_address;
   size_t  pin_size;
   size_t  mapSize;
   uint32_t offset = 0;
   size_t  minSize = 0;
   uint32_t hdrBytes = 0;

   struct GpuData   * data;
   struct GpuBuffer * buffer;
   struct GpuNvidiaData dat;

   data = (struct GpuData *)dev->utilData;

   // Copy data from user space
   if ((ret = copy_from_user(&dat, (void *)arg, sizeof(struct GpuNvidiaData)))) {
      dev_warn(dev->device, "Gpu_AddNvidia: copy_from_user failed. ret=%i, user=%p kern=%p\n", ret, (void *)arg, &dat);
      return -1;
   }

   if (!dat.size) {
      dev_warn(dev->device, "Gpu_AddNvidia: error: Buffer has size of 0 bytes\n");
      return -EINVAL;
   }

   if ((dat.size & ~GPU_BOUND_MASK) != 0) {
      dev_warn(dev->device, "Gpu_AddNvidia: error: memory size (%u) is not a multiple of GPU page size (%llu)\n",
         dat.size, GPU_BOUND_SIZE);
      return -EINVAL;
   }

   // Memory must be aligned to GPU page boundary to avoid GpuAsyncCore writing out-of-bounds
   if ((dat.address & GPU_BOUND_MASK) != dat.address) {
      dev_warn(dev->device, "Gpu_AddNvidia: error: memory must be aligned to GPU page boundary (0x%llX bytes). address=0x%llX, size=0x%X\n",
         GPU_BOUND_SIZE, dat.address, dat.size);
      return -EINVAL;
   }

   // Check if another PID already owns this GpuAsyncCore state
   pid_t pid = atomic64_cmpxchg(&data->tgid, 0, current->tgid);
   if (pid != 0 && pid != current->tgid) {
      dev_warn(dev->device, "Gpu_AddNvidia: error: Calling PID (%d) GpuAsyncCore state already locked by PID %d\n",
               current->tgid, pid);
      return -EBUSY;
   }

   // Set buffer pointers based on the operation mode (write/read)
   if (dat.write) {
      if (data->writeBuffers.count >= data->maxBuffers) {
         dev_warn(dev->device, "Gpu_AddNvidia: Too many write buffers: max %u\n", data->maxBuffers);
         if (pid == 0) atomic64_set(&data->tgid, 0);
         return -EINVAL;
      }
      buffer = &(data->writeBuffers.list[data->writeBuffers.count]);
   } else {
      if (data->readBuffers.count >= data->maxBuffers) {
         dev_warn(dev->device, "Gpu_AddNvidia: Too many read buffers: max %u\n", data->maxBuffers);
         if (pid == 0) atomic64_set(&data->tgid, 0);
         return -EINVAL;
      }
      buffer = &(data->readBuffers.list[data->readBuffers.count]);
   }

   // Initialize buffer properties
   buffer->write = dat.write;
   buffer->address = dat.address;
   buffer->size = dat.size;
   buffer->pageTable = 0;
   buffer->dmaMapping = 0;
   buffer->dev = dev;

   virt_start = buffer->address;

   // Align pin size to page boundary (64k)
   pin_size = (buffer->address + buffer->size - virt_start + GPU_BOUND_OFFSET) & GPU_BOUND_MASK;

   dev_warn(dev->device, "Gpu_AddNvidia: attempting to map. address=0x%llx, size=%i, virt_start=0x%llx, pin_size=%li, write=%i\n",
         buffer->address, buffer->size, virt_start, pin_size, buffer->write);

   // Map GPU memory through NVIDIA P2P API
   ret = nvidia_p2p_get_pages(0, 0, virt_start, pin_size, &(buffer->pageTable), Gpu_FreeNvidia, buffer);

   if (ret == 0) {
      dev_warn(dev->device, "Gpu_AddNvidia: mapped memory with address=0x%llx, size=%i, page count=%i, write=%i\n", buffer->address, buffer->size, buffer->pageTable->entries, buffer->write);

      // DMA map the pages
      ret = nvidia_p2p_dma_map_pages(dev->pcidev, buffer->pageTable, &(buffer->dmaMapping));
      dev_warn(dev->device, "Gpu_AddNvidia: dma map done. ret = %i\n", ret);

      if (ret != 0) {
         dev_warn(dev->device, "Gpu_AddNvidia: error mapping page tables ret=%i\n", ret);
         // Release the pin taken by nvidia_p2p_get_pages. Nothing was registered, so the
         // slot must not be left with pinned pages or a live free callback.
         nvidia_p2p_put_pages(0, 0, virt_start, buffer->pageTable);
         buffer->pageTable = 0;
         if (pid == 0) atomic64_set(&data->tgid, 0);
         return -1;
      } else {
         // Determine how much memory is contiguous
         mapSize = 0;
         for (x=0; x < buffer->dmaMapping->entries; x++) {
            if (buffer->dmaMapping->dma_addresses[0] + mapSize == buffer->dmaMapping->dma_addresses[x]) {
               mapSize += GPU_BOUND_SIZE;
            } else {
               break;
            }
         }

         dma_address = buffer->dmaMapping->dma_addresses[0];

         if (x < buffer->dmaMapping->entries) {
            dev_warn(dev->device, "Gpu_AddNvidia: non-contiguous GPU memory detected: requested %d pages, only got %i pages\n", buffer->dmaMapping->entries, x);
         }

         dev_warn(dev->device, "Gpu_AddNvidia: dma address 0 = 0x%llx, adjusted dma address 0 = 0x%llx, total = %li, pages = %i\n",
               buffer->dmaMapping->dma_addresses[0], dma_address, mapSize, x);

         // Update buffer count and write DMA addresses to device
         if (buffer->write) {
            // The firmware writes the DMA header at the buffer base and the payload DATA_BYTES_C bytes
            // after it, so the size programmed below is the payload room, not the whole pinned size
            hdrBytes = readGpuAsyncReg(data->base, &GpuAsyncReg_DmaDataBytes);

            // Bit of a hack to catch V4+ API misuses. Since v4 has only one maxSize register, it needs to match for all buffers
            minSize = (data->version >= 4) ? readGpuAsyncReg(data->base, &GpuAsyncReg_RemoteWriteMaxSizeV4) : 0;
            if (minSize > 1 && minSize != (mapSize - hdrBytes)) {
               dev_warn(dev->device, "Gpu_AddNvidia: payload size=%zu does not match last configured payload size of %zu. Write buffers must all be identically sized\n",
                  mapSize - hdrBytes, minSize);
               // Undo the DMA mapping and the pin before rejecting the buffer
               nvidia_p2p_dma_unmap_pages(dev->pcidev, buffer->pageTable, buffer->dmaMapping);
               buffer->dmaMapping = 0;
               nvidia_p2p_put_pages(0, 0, virt_start, buffer->pageTable);
               buffer->pageTable = 0;
               if (pid == 0) atomic64_set(&data->tgid, 0);
               return -EINVAL;
            }

            // Compute version specific offsets
            if (data->version < 4) {
               offset = GPU_ASYNC_REG_WRITE_BASE_V1 + data->writeBuffers.count * 16;
            } else {
               offset = GPU_ASYNC_REG_WRITE_BASE_V4 + data->writeBuffers.count * 8;
            }

            writel(dma_address & 0xFFFFFFFF, data->base + offset);
            writel((dma_address >> 32) & 0xFFFFFFFF, data->base + offset + 0x4);

            if (data->version < 4) {
               writel(mapSize - hdrBytes, data->base + GPU_ASYNC_REG_WRITE_BASE_V1 + data->writeBuffers.count * 16ULL + 0x8);
            } else {
               writeGpuAsyncReg(data->base, &GpuAsyncReg_RemoteWriteMaxSizeV4, mapSize - hdrBytes);
            }
            data->writeBuffers.count++;
         } else {
            // Compute version specific offsets
            if (data->version < 4) {
               offset = GPU_ASYNC_REG_READ_BASE_V1 + data->readBuffers.count * 16;
            } else {
               offset = GPU_ASYNC_REG_READ_BASE_V4 + data->readBuffers.count * 8;
            }

            writel(dma_address & 0xFFFFFFFF, data->base + offset);
            writel((dma_address >> 32) & 0xFFFFFFFF, data->base + offset + 0x4);
            data->readBuffers.count++;
         }
      }
   } else {
      dev_warn(dev->device, "Gpu_AddNvidia: failed to pin memory with address=0x%llx. ret=%i\n", dat.address, ret);
      if (pid == 0) atomic64_set(&data->tgid, 0);
      return -1;
   }

   x = 0;

   if (data->writeBuffers.count > 0) {
      if (data->version < 4) {
         x |= 0x00000100;  // Set write-enable bit
         x |= (data->writeBuffers.count-1);  // Set the 0-based write buffer count
      } else {
         x &= ~(1 << 15);  // Clear write-enable bit; User space must call gpuEnableTx to set this.
         x |= (data->writeBuffers.count-1) & 0x7FFF;  // Set the 0-based write buffer count
      }
   }

   if (data->readBuffers.count > 0) {
      if (data->version < 4) {
         x |= 0x01000000;  // Set read-enable bit
         x |= (data->readBuffers.count-1) << 16;  // Set the 0-based read buffer count
      } else {
         x &= ~(1 << 31);  // Clear read-enable bit; User space must call gpuEnableRx to set this.
         x |= (data->readBuffers.count-1) << 16;  // Set the 0-based read buffer count
      }
   }

   data->disabled = 0;
   writel(x, data->base+0x008);
   return 0;
}

/**
 * Gpu_ClearBufferRegs - Clear register state on the FPGA
 * Safe to call multiple times.
 *
 * @dev: The underlying DMA device to free the buffers on
 */
static void Gpu_ClearBufferRegs(struct DmaDevice* dev) {
   uint32_t x;
   u64 offset;
   ktime_t waitStart;

   struct GpuData *data;
   struct GpuBuffer *buffer;

   // Retrieve the GPU specific data from the DMA device
   data = (struct GpuData *)dev->utilData;

   // Skip this code if this has already been disabled.
   if (data->disabled)
      return;

   // Disable reads and writes before freeing underlying buffers.
   writel(0, data->base + 0x008);

   // GpuAsyncV4 has no "DMA complete" indicator, so we need to delay for a bit while pending transactions complete.
   // This is far from scientific; I'm just choosing a value (50ms) that *should* prevent crashes...
   if (data->version < 5) {
      if (!data->disabled)
         fsleep(50000);
      data->disabled = 1;
   } else {
      // V5+: Spin on write/read enable readback. This will get cleared once the FPGA has completed all RDMA transactions to the GPU.
      waitStart = ktime_get();
      while (readl(data->base + 0x44) != 0) {
         cpu_relax();

         // Avoid hanging the system if there's a stalled transfer
         if (ktime_to_ms(ktime_sub(ktime_get(), waitStart)) > 1000) {
            dev_warn(dev->device, "Gpu_ClearBufferRegs: Possible stalled DMA; already waited for 1s\n");
            break;
         }
      }
      data->disabled = 1;
   }

   // Clear out remote write size register
   if (data->version >= 4) {
      writeGpuAsyncReg(data->base, &GpuAsyncReg_RemoteWriteMaxSizeV4, 0);
   }

   // Clear out the write buffer registers
   for (x = 0; x < data->writeBuffers.count; x++) {
      buffer = &(data->writeBuffers.list[x]);

      // Compute version specific offsets
      if (data->version < 4) {
         offset = GPU_ASYNC_REG_WRITE_BASE_V1 + x * 16;
      } else {
         offset = GPU_ASYNC_REG_WRITE_BASE_V4 + x * 8;
      }

      // Clear address register; firmware may initiate an rdma transaction even when dropEn=1, which
      // typically leads to a hang in the GPU software under some circumstances. This is usually a problem
      // when 2 or more FPGAs end up with the same physical addresses in these registers (e.g. if you're running
      // an application against multiple different FPGAs and one GPU)
      writel(0, data->base + offset);
      writel(0, data->base + offset + 0x4);

      dev_warn(dev->device, "Gpu_ClearBufferRegs: unmapped write memory with address=0x%llx\n", buffer->address);
   }

   // Clear out the read buffer registers
   for (x = 0; x < data->readBuffers.count; x++) {
      buffer = &(data->readBuffers.list[x]);

      // Compute version specific offsets
      if (data->version < 4) {
         offset = GPU_ASYNC_REG_READ_BASE_V1 + x * 16;
      } else {
         offset = GPU_ASYNC_REG_READ_BASE_V4 + x * 8;
      }

      // See comment in the previous for loop for why this is done.
      writel(0, data->base + offset);
      writel(0, data->base + offset + 0x4);

      dev_warn(dev->device, "Gpu_ClearBufferRegs: unmapped read memory with address=0x%llx\n", buffer->address);
   }

   // Reset the buffer counts
   data->writeBuffers.count = 0;
   data->readBuffers.count = 0;

   // Release GpuAsyncCore to other processes
   atomic64_set(&data->tgid, 0);

   return;
}

/**
 * Gpu_RemNvidia - Remove NVIDIA GPU memory mappings
 * @dev: pointer to the DMA device structure
 * @arg: argument specifying additional command or data (unused in this function)
 *
 * This function disables the GpuAsyncCore engines and clears the buffer address
 * registers (Gpu_ClearBufferRegs), then unmaps the write and read buffers with
 * nvidia_p2p_dma_unmap_pages. The pages stay pinned until the NVIDIA driver invokes
 * the Gpu_FreeNvidia callback. Only the process that registered the buffers may call it.
 *
 * Return: 0 on success, -EBUSY if the caller does not own the GpuAsyncCore state.
 */
int32_t Gpu_RemNvidia(struct DmaDevice *dev, uint64_t arg) {
   uint32_t x;
   int ret;

   struct GpuData *data;
   struct GpuBuffer *buffer;
   uint32_t wrCount, rdCount;

   // Retrieve the GPU specific data from the DMA device
   data = (struct GpuData *)dev->utilData;

   dev_info(dev->device, "Gpu_RemNvidia: Called\n");

   // Ensure the calling PID actually owns the state
   pid_t pid = atomic64_cmpxchg(&data->tgid, current->tgid, 0);
   if (pid != current->tgid) {
      dev_warn(dev->device, "Gpu_RemNvidia: Called by PID (%d) that doesn't own the GpuAsyncCore state!\n",
               current->tgid);
      return -EBUSY;
   }

   // Snapshot the counts: Gpu_ClearBufferRegs resets them and the unmap loops below need them
   wrCount = data->writeBuffers.count;
   rdCount = data->readBuffers.count;

   // Clear out FPGA state, disable DMAs
   Gpu_ClearBufferRegs(dev);

   // Unmap write pages
   for (x = 0; x < wrCount; x++) {
      buffer = &(data->writeBuffers.list[x]);

      ret = nvidia_p2p_dma_unmap_pages(dev->pcidev, buffer->pageTable, buffer->dmaMapping);
      if (ret != 0) {
         dev_warn(dev->device, "Gpu_RemNvidia: nvidia_p2p_dma_unmap_pages returned %d\n", ret);
      }
   }

   // Unmap read pages
   for (x = 0; x < rdCount; x++) {
      buffer = &(data->readBuffers.list[x]);

      ret = nvidia_p2p_dma_unmap_pages(dev->pcidev, buffer->pageTable, buffer->dmaMapping);
      if (ret != 0) {
         dev_warn(dev->device, "Gpu_RemNvidia: nvidia_p2p_dma_unmap_pages returned %d\n", ret);
      }
   }

   return 0;
}

/**
 * Gpu_FreeNvidia - Release NVIDIA GPU resources.
 * @data: Pointer to the device-specific data
 *
 * This is called for each buffer by the NVIDIA unpin callback, and frees the page table.
 * DMA mappings are released only by an explicit GPU_Rem_Nvidia_Memory ioctl (Gpu_RemNvidia);
 * the driver does not unmap them when the device fd is closed or the device is removed.
 */
void Gpu_FreeNvidia(void *data) {
   int r;
   struct GpuBuffer *buffer = data;

   // Disable DMAs, clear out registers on the FPGA side.
   Gpu_ClearBufferRegs(buffer->dev);

   // Free the underlying page table
   if ((r = nvidia_p2p_free_page_table(buffer->pageTable)) != 0) {
      dev_warn(buffer->dev->device, "Gpu_FreeNvidia: nvidia_p2p_free_page_table returned %d!\n", r);
   }
   buffer->pageTable = NULL;
}

/**
 * Gpu_SetWriteEn - Set write enable for buffer
 * @dev: pointer to the DMA device structure
 * @arg: user space argument pointing to buffer index
 *
 * This function enables a DMA buffer for DMA operations.
 *
 * Return: 0 on success, negative error code on failure.
 */
int32_t Gpu_SetWriteEn(struct DmaDevice *dev, uint64_t arg) {
   uint32_t idx;
   uint32_t ret;
   uint32_t offset = 0;

   struct GpuData   * data;

   data = (struct GpuData *)dev->utilData;

   // Check for calling process ownership. Unlocked GpuAsyncCore is OK
   pid_t pid = atomic64_read(&data->tgid);
   if (pid && pid != current->tgid) {
      dev_warn(dev->device, "Gpu_SetWriteEn: Called by non-owner PID (%d)\n",
               current->tgid);
      return -EBUSY;
   }

   // Copy data from user space
   if ((ret = copy_from_user(&idx, (void *)arg, sizeof(uint32_t)))) {
      dev_warn(dev->device, "Gpu_SetWriteEn: copy_from_user failed. ret=%i, user=%p\n", ret, (void *)arg);
      return -EINVAL;
   }

   if ( idx >= data->writeBuffers.count ) {
      dev_warn(dev->device, "Gpu_SetWriteEn: Invalid write buffer index idx=%i, count=%i\n", idx, data->writeBuffers.count);
      return -EINVAL;
   }

   if (data->version < 4) {
      offset = GPU_ASYNC_REG_WRITE_DETECT_BASE_V1 + idx * 4;
   } else {
      offset = GPU_ASYNC_REG_WRITE_DETECT_BASE_V4 + idx * 4;
   }

   writel(0x1, data->base + offset);

   return 0;
}

/**
 * Gpu_BulkSetWriteEn - Set write enable for the list of GPU buffers
 * @dev: Pointer to the DMA device structure
 * @arg: User space argument pointing to a bit vector of buffers to enable.
 *
 * This function enables multiple DMA buffers for DMA operations.
 *
 * Return: 0 on success, negative error code on failure.
 */
int32_t Gpu_BulkSetWriteEn(struct DmaDevice *dev, uint64_t arg) {
   struct GpuData *data = dev->utilData;
   struct GpuSetWriteEnData gpuEnData;
   uint32_t writeDetBase;
   int ret, i;

   // We make assumptions about the underlying type here.
   BUILD_BUG_ON(sizeof(gpuEnData.buffers[0]) != sizeof(uint32_t));

   // Check for calling process ownership. Unlocked GpuAsyncCore is OK
   pid_t pid = atomic64_read(&data->tgid);
   if (pid && pid != current->tgid) {
      dev_warn(dev->device, "Gpu_BulkSetWriteEn: Called by non-owner PID (%d)\n",
               current->tgid);
      return -EBUSY;
   }

   // Copy data from user space
   if ((ret = copy_from_user(&gpuEnData, (void *)arg, sizeof(struct GpuSetWriteEnData)))) {
      dev_warn(dev->device, "Gpu_BulkSetWriteEn: copy_from_user failed. ret=%i, user=%p\n", ret, (void *)arg);
      return -EINVAL;
   }

   if (data->version < 4) {
      writeDetBase = GPU_ASYNC_REG_WRITE_DETECT_BASE_V1;
   } else {
      writeDetBase = GPU_ASYNC_REG_WRITE_DETECT_BASE_V4;
   }

   // Validate buffer indices before resetting anything
   if (data->writeBuffers.count < MAX_GPU_BUFFERS) {
      i = data->writeBuffers.count;

      // Check first word for stragglers
      if (gpuEnData.buffers[i / 32] & ~((1u << i % 32)-1)) {
         dev_warn(dev->device, "Gpu_BulkSetWriteEn: Out of range buffer index. Must be 0 <= index < writeBuffers.count=%d\n",
                  data->writeBuffers.count);
         return -EINVAL;
      }

      i += 32;

      // Everything else should be zero.
      for (; i < MAX_GPU_BUFFERS; i += 32) {
         if (gpuEnData.buffers[i / 32]) {
            dev_warn(dev->device, "Gpu_BulkSetWriteEn: Out of range buffer index. Must be 0 <= index < writeBuffers.count=%d\n",
                     data->writeBuffers.count);
            return -EINVAL;
         }
      }
   }

   // Reset all of the buffers
   for (i = 0; i < data->writeBuffers.count; ++i) {
      if (gpuEnData.buffers[i / 32] & (1u << (i % 32))) {
         writel(0x1, data->base + writeDetBase + i * 4);
      }
   }

   return 0;
}

/**
 * Gpu_Show - Show information about DataGpu internal state
 * @s: Sequence file pointer to write to
 * @dev: Device to read from
 */
void Gpu_Show(struct seq_file *s, struct DmaDevice *dev) {
   u32 i;
   struct GpuData* data = (struct GpuData*)dev->utilData;
   if (unlikely(!data)) {
      BUG();
      return;
   }

   // The count registers hold the 0-based last index, so they read 0 with no
   // buffers as well as with one. The firmware readback (+1) is printed with
   // the number of buffers the driver has registered next to it.
   u32 readBuffCnt = 0;
   u32 writeBuffCnt = 0;
   u32 writeEnable = 0;
   u32 readEnable = 0;
   u32 maxBuffers = 0;

   if (data->version < 4) {
      readBuffCnt = readGpuAsyncReg(data->base, &GpuAsyncReg_ReadCountV1)+1;
      writeBuffCnt = readGpuAsyncReg(data->base, &GpuAsyncReg_WriteCountV1)+1;
      writeEnable = readGpuAsyncReg(data->base, &GpuAsyncReg_WriteEnableV1);
      readEnable = readGpuAsyncReg(data->base, &GpuAsyncReg_ReadEnableV1);
      maxBuffers = readGpuAsyncReg(data->base, &GpuAsyncReg_MaxBuffersV1);
   } else {
      readBuffCnt = readGpuAsyncReg(data->base, &GpuAsyncReg_ReadCountV4)+1;
      writeBuffCnt = readGpuAsyncReg(data->base, &GpuAsyncReg_WriteCountV4)+1;
      writeEnable = readGpuAsyncReg(data->base, &GpuAsyncReg_WriteEnableV4);
      readEnable = readGpuAsyncReg(data->base, &GpuAsyncReg_ReadEnableV4);
      maxBuffers = readGpuAsyncReg(data->base, &GpuAsyncReg_MaxBuffersV4);
   }

   seq_printf(s, "\n---------------- DataGPU State ----------------\n");
   seq_printf(s, "    GpuAsyncCore Offset : 0x%X\n", data->offset);
   seq_printf(s, "   GpuAsyncCore Version : %d\n", data->version);
   seq_printf(s, "            Max Buffers : %u\n", maxBuffers);
   seq_printf(s, "     Write Buffer Count : %u (%u registered)\n", writeBuffCnt, data->writeBuffers.count);
   seq_printf(s, "           Write Enable : %u\n", writeEnable);
   seq_printf(s, "      Read Buffer Count : %u (%u registered)\n", readBuffCnt, data->readBuffers.count);
   seq_printf(s, "            Read Enable : %u\n", readEnable);
   seq_printf(s, "         RX Frame Count : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_RxFrameCnt));
   seq_printf(s, "         TX Frame Count : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_TxFrameCnt));
   seq_printf(s, "  AXI Write Error Count : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_AxiWriteErrorCnt));
   if (data->version >= 2)  // Added in V2
      seq_printf(s, "AXI Write Timeout Count : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_AxiWriteTimeoutCnt));
   if (data->version >= 3) {  // Added in V3
      seq_printf(s, "      Min Write Buffers : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_MinWriteBuffer));
      seq_printf(s, "       Max Read Buffers : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_MaxReadBuffer));
   }
   seq_printf(s, "   AXI Read Error Count : %u\n", readGpuAsyncReg(data->base, &GpuAsyncReg_AxiReadErrorCnt));
   seq_printf(s, "         Owning Process : %llu\n", (u64)atomic64_read(&data->tgid));

   for (i = 0; i < writeBuffCnt && writeEnable; ++i) {
      u32 wal, wah, ws;
      if (data->version < 4) {
         wal = readl(data->base + GPU_ASYNC_REG_WRITE_ADDR_L_OFFSET_V1(i));
         wah = readl(data->base + GPU_ASYNC_REG_WRITE_ADDR_H_OFFSET_V1(i));
         ws = readl(data->base + GPU_ASYNC_REG_WRITE_SIZE_OFFSET_V1(i));
      } else {
         wal = readl(data->base + GPU_ASYNC_REG_WRITE_ADDR_L_OFFSET_V4(i));
         wah = readl(data->base + GPU_ASYNC_REG_WRITE_ADDR_H_OFFSET_V4(i));
         ws = readGpuAsyncReg(data->base, &GpuAsyncReg_RemoteWriteMaxSizeV4);
      }

      seq_printf(s, "\n-------- Write Buffer %u --------\n", i);
      seq_printf(s, "  Write Address : 0x%llX\n", ((u64)wah << 32) | wal);
      seq_printf(s, "     Write Size : 0x%X\n", ws);
   }

   for (i = 0; i < readBuffCnt && readEnable; ++i) {
      u32 ral, rah, rs;
      if (data->version < 4) {
         ral = readl(data->base + GPU_ASYNC_REG_READ_ADDR_L_OFFSET_V1(i));
         rah = readl(data->base + GPU_ASYNC_REG_READ_ADDR_H_OFFSET_V1(i));
         rs = readl(data->base + GPU_ASYNC_REG_REMOTE_READ_SIZE_OFFSET_V1(i));
      } else {
         ral = readl(data->base + GPU_ASYNC_REG_READ_ADDR_L_OFFSET_V4(i));
         rah = readl(data->base + GPU_ASYNC_REG_READ_ADDR_H_OFFSET_V4(i));
         rs = readl(data->base + GPU_ASYNC_REG_REMOTE_READ_SIZE_OFFSET_V4(i));
      }
      seq_printf(s, "\n-------- Read Buffer %u --------\n", i);
      seq_printf(s, "  Read Address : 0x%llX\n", ((u64)rah << 32) | ral);
      seq_printf(s, "     Read Size : 0x%X\n", rs);
   }
}

/**
 * @brief Toggles the write enable bit
 * @param dev The device
 * @param enable Enable or disable. Treated as a boolean.
 */
int32_t Gpu_EnableTx(struct DmaDevice *dev, uint64_t enable) {
   struct GpuData* data = (struct GpuData*)dev->utilData;

   // Check for calling process ownership. Unlocked GpuAsyncCore is OK
   pid_t pid = atomic64_read(&data->tgid);
   if (pid && pid != current->tgid) {
      dev_warn(dev->device, "Gpu_EnableTx: Called by non-owner PID (%d)\n",
               current->tgid);
      return -EBUSY;
   }

   const struct GpuAsyncRegister* theReg = NULL;
   if (data->version < 4) {
      theReg = &GpuAsyncReg_WriteEnableV1;
   } else {
      theReg = &GpuAsyncReg_WriteEnableV4;
   }

   writeGpuAsyncReg(data->base, theReg, !!enable);
   return 0;
}

/**
 * @brief Toggles the read enable bit
 * @param dev The device
 * @param enable Enable or disable. Treated as a boolean.
 */
int32_t Gpu_EnableRx(struct DmaDevice *dev, uint64_t enable) {
   struct GpuData* data = (struct GpuData*)dev->utilData;

   // Check for calling process ownership. Unlocked GpuAsyncCore is OK
   pid_t pid = atomic64_read(&data->tgid);
   if (pid && pid != current->tgid) {
      dev_warn(dev->device, "Gpu_EnableRx: Called by non-owner PID (%d)\n",
               current->tgid);
      return -EBUSY;
   }

   const struct GpuAsyncRegister* theReg = NULL;
   if (data->version < 4) {
      theReg = &GpuAsyncReg_ReadEnableV1;
   } else {
      theReg = &GpuAsyncReg_ReadEnableV4;
   }

   writeGpuAsyncReg(data->base, theReg, !!enable);
   return 0;
}
