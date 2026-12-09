/**
 *-----------------------------------------------------------------------------
 * Title      : Top level module
 * ----------------------------------------------------------------------------
 * Description:
 * Top level module types and functions.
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
#include <pgp_top.h>
#include <dma_common.h>
#include <pgp_gen2.h>
#include <pgp_gen3.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/stat.h>

// Init Configuration values
int cfgTxCount = 32;
int cfgRxCount = 32;
int cfgSize    = 2097152;
int cfgMode    = BUFF_COHERENT;
int cfgCont    = 1;

// Global array of devices
struct DmaDevice gDmaDevices[MAX_DMA_DEVICES];

// PCI device IDs
static struct pci_device_id PgpCard_Ids[] = {
   { PCI_DEVICE(PCI_VENDOR_ID_SLAC,   PCI_DEVICE_ID_GEN2)   },
   { PCI_DEVICE(PCI_VENDOR_ID_SLAC,   PCI_DEVICE_ID_GEN3)   },
   { 0, }
};

// Module Name
#define MOD_NAME "pgpcard"

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Driver for SLAC PGP Gen2 and Gen3 PCIe cards");
MODULE_DEVICE_TABLE(pci, PgpCard_Ids);
module_init(PgpCard_Init);
module_exit(PgpCard_Exit);

// PCI driver structure
static struct pci_driver PgpCardDriver = {
  .name     = MOD_NAME,
  .id_table = PgpCard_Ids,
  .probe    = PgpCard_Probe,
  .remove   = PgpCard_Remove,
};

// Init Kernel Module
int32_t PgpCard_Init(void) {
   /* Validate buffer mode configuration before registering the driver, so an
    * invalid cfgMode fails insmod instead of leaving a module with no device. */
   if (cfgMode != BUFF_COHERENT && cfgMode != BUFF_STREAM) {
      pr_err("%s: Init: Invalid buffer mode = %i.\n", MOD_NAME, cfgMode);
      return(-EINVAL);
   }

   /* Allocate and clear memory for all devices. */
   memset(gDmaDevices, 0, sizeof(struct DmaDevice)*MAX_DMA_DEVICES);

   pr_info("%s: Init\n", MOD_NAME);

   // Init structures
   gCl = NULL;
   gDmaDevCount = 0;

   // Register driver
   return(pci_register_driver(&PgpCardDriver));
}


// Exit Kernel Module
void PgpCard_Exit(void) {
   pr_info("%s: Exit.\n", MOD_NAME);
   pci_unregister_driver(&PgpCardDriver);
}


// Create and init device
int PgpCard_Probe(struct pci_dev *pcidev, const struct pci_device_id *dev_id) {
   struct DmaDevice *dev;
   struct hardware_functions *hfunc;

   int32_t x;
   int32_t slot;
   int32_t ret;

   if (cfgMode != BUFF_COHERENT && cfgMode != BUFF_STREAM) {
      pr_warn("%s: Probe: Invalid buffer mode = %i.\n", MOD_NAME, cfgMode);
      return(-1);
   }

   // First check for valid device
   switch (pcidev->device) {
      case PCI_DEVICE_ID_GEN2: hfunc = &(PgpCardG2_functions); break;
      case PCI_DEVICE_ID_GEN3: hfunc = &(PgpCardG3_functions); break;
      default:
         pr_warn("%s: Probe: Unknown device.\n", MOD_NAME);
         return (-1);
         break;
   }

   // Find empty structure. Track the result in a signed local rather than
   // id->driver_data: that field is kernel_ulong_t, so storing -1 there
   // yields ULONG_MAX and a "< 0" check can never fire.
   slot = -1;
   for (x = 0; x < MAX_DMA_DEVICES; x++) {
      if (gDmaDevices[x].baseAddr == 0) {
         slot = x;
         break;
      }
   }

   // Overflow
   if (slot < 0) {
      pr_warn("%s: Probe: Too Many Devices.\n", MOD_NAME);
      return (-1);
   }
   dev = &gDmaDevices[slot];
   dev->index = slot;

   // Create a device name
   snprintf(dev->devName, sizeof(dev->devName), "%s_%i", MOD_NAME, dev->index);

   // Set the device pointer before anything that logs through it. Dma_MapReg
   // reports via dev_info(dev->device, ...), which would otherwise run against
   // a NULL device.
   dev->device = &(pcidev->dev);

   // Enable the device
   ret = pci_enable_device(pcidev);
   if (ret) {
      dev_err(dev->device, "Probe: pci_enable_device() = %i.\n", ret);
      goto err_pre_en;
   }
   pci_set_master(pcidev);

   // PGP Gen2 and Gen3 are 32-bit DMA masters. State that explicitly rather
   // than relying on the implicit 32-bit default.
   if (dma_set_mask(dev->device, DMA_BIT_MASK(32)) ||
       dma_set_coherent_mask(dev->device, DMA_BIT_MASK(32))) {
      dev_err(dev->device, "Probe: Failed to set 32-bit DMA mask.\n");
      ret = -EINVAL;
      goto err_post_en;
   }

   // Get Base Address of registers from pci structure.
   dev->baseAddr = pci_resource_start(pcidev, 0);
   dev->baseSize = pci_resource_len(pcidev, 0);

   // Remap the I/O register block so that it can be safely accessed.
   if (Dma_MapReg(dev) < 0) {
      dev_err(dev->device, "Probe: Failed to map register space.\n");
      ret = -ENOMEM;
      goto err_unmap;
   }

   // Set configuration
   dev->cfgTxCount = cfgTxCount;
   dev->cfgRxCount = cfgRxCount;
   dev->cfgSize    = cfgSize;
   dev->cfgMode    = cfgMode;
   dev->cfgCont    = cfgCont;

   // Get IRQ from pci_dev structure.
   dev->irq = pcidev->irq;

   // Set device fields
   dev->hwFunc = hfunc;

   dev->rwBase = dev->base;
   dev->rwSize = 0x400;

   // Call common dma init function
   ret = Dma_Init(dev);
   if (ret < 0) goto err_unmap;

   // Count the device only once it is fully up. Dma_Init's own cleanup path
   // destroys the shared class when gDmaDevCount is still 0, so incrementing
   // earlier would leak the class if Dma_Init failed on the first card.
   gDmaDevCount++;
   return(0);

err_unmap:
   Dma_UnmapReg(dev);              // Idempotent: safe even if Dma_MapReg never ran
err_post_en:
   pci_disable_device(pcidev);
err_pre_en:
   memset(dev, 0, sizeof(*dev));   // Release the slot we took in gDmaDevices
   return(ret);
}


// Cleanup device
void  PgpCard_Remove(struct pci_dev *pcidev) {
   uint32_t x;

   struct DmaDevice *dev = NULL;

   pr_info("%s: Remove: Remove called.\n", MOD_NAME);

   // Look for matching device
   for (x = 0; x < MAX_DMA_DEVICES; x++) {
      if (gDmaDevices[x].baseAddr == pci_resource_start(pcidev, 0)) {
         dev = &gDmaDevices[x];
         break;
      }
   }

   // Device not found
   if (dev == NULL) {
      pr_err("%s: Remove: Device Not Found.\n", MOD_NAME);
      return;
   }

   // Decrement count
   gDmaDevCount--;

   // Call common dma init function
   Dma_Clean(dev);
   // Disable device
   pci_disable_device(pcidev);

   pr_info("%s: Remove: Driver is unloaded.\n", MOD_NAME);
}

// Parameters
module_param(cfgTxCount, int, 0);
MODULE_PARM_DESC(cfgTxCount, "TX buffer count");

module_param(cfgRxCount, int, 0);
MODULE_PARM_DESC(cfgRxCount, "RX buffer count");

module_param(cfgSize, int, 0);
MODULE_PARM_DESC(cfgSize, "Rx/TX Buffer size");

module_param(cfgMode, int, 0);
MODULE_PARM_DESC(cfgMode, "RX buffer mode");

module_param(cfgCont, int, 0);
MODULE_PARM_DESC(cfgCont, "RX continue enable");

