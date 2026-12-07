/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 *    This header file defines the interface and structures for Direct
 *    Memory Access (DMA) operations within the kernel space. It provides
 *    a set of utility functions and structures to facilitate DMA transfers
 *    between the CPU and peripheral devices, aiming to abstract and simplify
 *    the DMA API usage for different hardware configurations.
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

#ifndef __DMA_COMMON_H__
#define __DMA_COMMON_H__

#include <linux/poll.h>
#include <linux/cdev.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/version.h>
#include <DmaDriver.h>
#include <dma_buffer.h>

#ifndef RHEL_RELEASE_VERSION
#define RHEL_RELEASE_VERSION(...) 0
#endif

#ifdef __GNUC__
#define MAYBE_UNUSED __attribute__((unused))
#else
#define MAYBE_UNUSED
#endif

// Maximum number of destination channels
#define DMA_MAX_DEST (8*DMA_MASK_SIZE)

// Forward declarations
struct hardware_functions;
struct DmaDesc;

// __poll_t was only added in v4.16. Provide our own typedef for older kernels.
#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 16, 0)
typedef uint32_t __poll_t;
#endif

/**
 * struct DmaDevice - Represents a DMA-capable device.
 * @baseAddr: Base physical address of the device's memory-mapped I/O region.
 * @baseSize: Size of the memory-mapped I/O region.
 * @base: Base virtual address pointer to the device's memory region.
 * @reg: Virtual address pointer to the device's register set.
 * @rwBase: Direct read/write virtual address within the device memory.
 * @rwSize: Size of the direct read/write region.
 * @bar2Addr: Base physical address of the auxiliary PCI BAR2 window, 0 if not mapped.
 * @bar2Size: Size of the auxiliary PCI BAR2 window.
 * @bar2Base: Base virtual address pointer to the auxiliary PCI BAR2 window, NULL if not mapped.
 * @cfgSize: Size in bytes of each RX/TX DMA buffer (cfgSize module parameter).
 * @cfgTxCount: Transmit buffer count configuration.
 * @cfgRxCount: Receive buffer count configuration.
 * @cfgMode: Operating mode configuration.
 * @cfgCont: Continuous mode setting.
 * @cfgIrqHold: IRQ hold-off configuration.
 * @cfgBgThold: Background threshold configuration (array of 8 values).
 * @cfgIrqDis: IRQ disable flag.
 * @cfgTimeout: DMA write timeout in clock cycles (firmware version 5 and later).
 * @index: Device index.
 * @major: Major number assigned to the device.
 * @devNum: Device number.
 * @devName: Device name.
 * @charDev: Character device structure.
 * @device: Generic device structure.
 * @pcidev: Associated PCI device structure.
 * @hwFunc: Pointer to hardware-specific functions.
 * @destMask: Destination mask for DMA operations.
 * @hwData: Hardware-specific data.
 * @utilData: Utility data for driver use.
 * @debug: Debug flag.
 * @gpuEn: GPU async support detected and enabled.
 * @gpuVer: GpuAsyncCore version register value, 0 when absent.
 * @version: DMA engine (AxiStreamDmaV2) version register value.
 * @irq: IRQ number.
 * @writeHwLock: Spinlock for hardware write operations.
 * @commandLock: Spinlock for command operations.
 * @maskLock: Spinlock for destination mask operations.
 * @desc: Array of pointers to descriptor structures for DMA channels.
 * @txBuffers: List of transmit buffers.
 * @rxBuffers: List of receive buffers.
 * @tq: Transmit queue structure.
 * @regMapVersion: The register map version.
 * @hwmonPrivate: Private data for the AXI Hwmon interface (axi_hwmon.c)
 *
 * This structure defines a DMA device, including its configuration,
 * memory regions, buffer management, and associated locks.
 */

struct DmaDevice {
   // PCI address regions
   phys_addr_t baseAddr;
   uint32_t    baseSize;

   // Base pointer to memory region
   __iomem uint8_t * base;

   // Register pointers, may be the same as reg
   __iomem void * reg;  // hardware specific

   // Direct read/write offset and size
   __iomem uint8_t * rwBase;
   uint32_t  rwSize;

   // Auxiliary PCI BAR2 window, reached through the register ioctls at
   // DMA_BAR2_ADDR_OFFSET. Left zeroed when the device has no such window.
   phys_addr_t       bar2Addr;
   resource_size_t   bar2Size;
   __iomem uint8_t * bar2Base;

   // Configuration
   uint32_t cfgSize;
   uint32_t cfgTxCount;
   uint32_t cfgRxCount;
   uint32_t cfgMode;
   uint32_t cfgCont;
   uint32_t cfgIrqHold;
   uint32_t cfgBgThold[8];
   uint32_t cfgIrqDis;
   uint32_t cfgTimeout;

   // Device tracking
   uint32_t        index;
   uint32_t        major;
   dev_t           devNum;
   char            devName[50];
   struct cdev     charDev;
   struct device * device;
   struct pci_dev *pcidev;

   // Card Info
   struct hardware_functions * hwFunc;
   uint8_t destMask[DMA_MASK_SIZE];
   void *  hwData;
   void *  utilData;

   // Debug flag
   uint8_t debug;

   // GPU-capable flag
   uint8_t gpuEn;
   uint8_t gpuVer;

   uint8_t version;

   // IRQ
   uint32_t irq;

   // Locks
   spinlock_t writeHwLock;
   spinlock_t commandLock;
   spinlock_t maskLock;

   // Owners
   struct DmaDesc * desc[DMA_MAX_DEST];

   // Transmit/receive buffer list
   struct DmaBufferList txBuffers;
   struct DmaBufferList rxBuffers;

   // Transmit queue
   struct DmaQueue tq;

   void* hwmonPrivate;

   uint32_t regMapVersion;
};

/**
 * struct DmaDesc - DMA descriptor for a device.
 * @destMask: Destination mask for DMA transfers.
 * @q: Receive queue for the descriptor.
 * @async_queue: Asynchronous notification queue.
 * @dev: Back-pointer to the associated DmaDevice.
 * @indexScratch: Scratch array for buffer indexes passed through the return-index ioctl.
 * @readDataScratch: Scratch array of DmaReadData structures for read().
 * @buffListScratch: Scratch array of buffer pointers for read() and the return-index ioctl.
 * @readScratchCount: Number of elements in readDataScratch (cfgRxCount + cfgTxCount).
 * @indexScratchCount: Number of elements in indexScratch.
 * @buffListScratchCount: Number of elements in buffListScratch.
 * @mutex: Serializes read() and the return-index ioctl on this descriptor.
 *
 * This structure represents a DMA descriptor, which is used to manage
 * DMA transfers for a specific destination or set of destinations.
 */
struct DmaDesc {
   // Mask of destinations
   uint8_t destMask[DMA_MASK_SIZE];

   // Receive queue
   struct DmaQueue q;

   // Async queue
   struct fasync_struct *async_queue;

   // Pointer back to card structure
   struct DmaDevice * dev;

   // Scratch data buffers for ioctl and read operations
   uint32_t* indexScratch;
   struct DmaReadData* readDataScratch;
   struct DmaBuffer** buffListScratch;

   // Number of elements in the read scratch buffer. Corresponds to cfgRxCount + cfgTxCount
   uint32_t readScratchCount;

   // Number of elements in the index scratch buffer.
   uint32_t indexScratchCount;

   // Number of elements in the buff list scratch buffer.
   uint32_t buffListScratchCount;

   // Operation guard
   struct mutex mutex;
};

/**
 * struct hardware_functions - Hardware-specific functions for a DMA device.
 * @irq: IRQ handler function.
 * @init: Initialization function.
 * @enable: Enable operation function.
 * @irqEnable: Enable or disable interrupts on the device
 * @clear: Clear operation function.
 * @retRxBuffer: Return received buffer function.
 * @sendBuffer: Send buffer function.
 * @command: Command execution function.
 * @seqShow: Function to display device information in a sequential file.
 *
 * This structure defines a set of hardware-specific operations that are
 * required to manage a DMA device. It includes functions for initialization,
 * buffer management, command processing, and debugging.
 */
struct hardware_functions {
   irqreturn_t (*irq)(int irq, void *dev_id);
   int         (*init)(struct DmaDevice *dev);
   void        (*enable)(struct DmaDevice *dev);
   void        (*clear)(struct DmaDevice *dev);
   void        (*irqEnable)(struct DmaDevice *dev, int mask);
   void        (*retRxBuffer)(struct DmaDevice *dev, struct DmaBuffer **buff, uint32_t count);
   int32_t     (*sendBuffer)(struct DmaDevice *dev, struct DmaBuffer **buff, uint32_t count);
   int32_t     (*command)(struct DmaDevice *dev, uint32_t cmd, uint64_t arg);
   void        (*seqShow)(struct seq_file *s, struct DmaDevice *dev);
};

// Global array of devices
extern struct DmaDevice gDmaDevices[];

// Number of active devices
extern uint32_t gDmaDevCount;

// Global variable for the device class
extern struct class * gCl;

// Function structure for below functions
extern struct file_operations DmaFunctions;

// class.devnode() took a const struct device * from kernel 6.2 (upstream
// commit ff62b8e6588f), backported to RHEL/Rocky 9.3's 5.14 kernel. Verified
// against kernel-devel: 9.2 (5.14.0-284) is non-const, 9.3 (5.14.0-362) is
// const. Defined once here so the prototype below and the definition in
// dma_common.c cannot disagree.
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 2, 0) || (defined(RHEL_RELEASE_CODE) && RHEL_RELEASE_CODE >= RHEL_RELEASE_VERSION(9, 3))
#define DMA_DEVNODE_CONST const
#else
#define DMA_DEVNODE_CONST
#endif

// Function prototypes
char *Dma_DevNode(DMA_DEVNODE_CONST struct device *dev, umode_t *mode);
int Dma_MapReg(struct DmaDevice *dev);
int Dma_Init(struct DmaDevice *dev);
void Dma_Clean(struct DmaDevice *dev);
int Dma_Open(struct inode *inode, struct file *filp);
int Dma_Release(struct inode *inode, struct file *filp);
ssize_t Dma_Read(struct file *filp, __user char *buffer, size_t count, loff_t *f_pos);
ssize_t Dma_Write(struct file *filp, __user const char *buffer, size_t count, loff_t* f_pos);
ssize_t Dma_Ioctl(struct file *filp, uint32_t cmd, unsigned long arg);
__poll_t Dma_Poll(struct file *filp, poll_table *wait);
int Dma_Mmap(struct file *filp, struct vm_area_struct *vma);
int Dma_Fasync(int fd, struct file *filp, int mode);
int Dma_ProcOpen(struct inode *inode, struct file *file);
void * Dma_SeqStart(struct seq_file *s, loff_t *pos);
void * Dma_SeqNext(struct seq_file *s, void *v, loff_t *pos);
void Dma_SeqStop(struct seq_file *s, void *v);
int Dma_SeqShow(struct seq_file *s, void *v);
int Dma_SetMaskBytes(struct DmaDevice *dev, struct DmaDesc *desc, uint8_t * mask);
int32_t Dma_WriteRegister(struct DmaDevice *dev, uint64_t arg);
int32_t Dma_ReadRegister(struct DmaDevice *dev, uint64_t arg);
void Dma_UnmapReg(struct DmaDevice *dev);

#endif  // __DMA_COMMON_H__
