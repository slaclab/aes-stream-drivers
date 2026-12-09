/**
 *-----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 *-----------------------------------------------------------------------------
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
#include <rce_top.h>
#include <dma_common.h>
#include <dma_buffer.h>
#include <axis_gen1.h>
#include <axis_gen2.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/stat.h>
#include <linux/pm_runtime.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/version.h>

// set_dma_ops() moved to <linux/dma-map-ops.h> when <linux/dma-mapping.h>
// was split in Linux 5.10; before that it comes from <asm/dma-mapping.h>.
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 10, 0)
#include <linux/dma-map-ops.h>
#endif

// Init Configuration values
int cfgTxCount0 = 8;
int cfgTxCount1 = 8;
int cfgTxCount2 = 8;
int cfgRxCount0 = 8;
int cfgRxCount1 = 8;
int cfgRxCount2 = 800;
int cfgSize0    = 4096*4;
int cfgSize1    = 4096;
int cfgSize2    = 4096*4;
int cfgMode0    = BUFF_COHERENT;
int cfgMode1    = BUFF_COHERENT;
int cfgMode2    = BUFF_ARM_ACP | AXIS2_RING_ACP;

struct DmaDevice gDmaDevices[MAX_DMA_DEVICES];

// Tables of device names
const char * RceDevNames[MAX_DMA_DEVICES] = {
   "axi_stream_dma_0",
   "axi_stream_dma_1",
   "axi_stream_dma_2",
   "axi_stream_dma_3",
};

// Module Name
#define MOD_NAME "axi_stream_dma"

MODULE_AUTHOR("Ryan Herbst");
MODULE_DESCRIPTION("AXI Stream DMA driver. V3");
MODULE_LICENSE("GPL");

static int Rce_DmaNop(struct device *dev) {
   return 0;
}

static const struct dev_pm_ops Rce_DmaOps = {
   .runtime_suspend = Rce_DmaNop,
   .runtime_resume = Rce_DmaNop,
};

static struct of_device_id Rce_DmaMatch[] = {
   { .compatible = MOD_NAME, },
   { /* This is filled with module_parm */ },
   { /* Sentinel */ },
};

static struct platform_driver Rce_DmaPdrv = {
   .probe  = Rce_Probe,
   .remove = Rce_Remove,
   .driver = {
      .name = MOD_NAME,
      .owner = THIS_MODULE,
      .pm = &Rce_DmaOps,
      .of_match_table = of_match_ptr(Rce_DmaMatch),
   },
};

module_platform_driver(Rce_DmaPdrv);

// Create and init device
int Rce_Probe(struct platform_device *pdev) {
   struct DmaDevice *dev;
   struct resource *res;

   int32_t      x;
   const char * tmpName = NULL;
   int32_t      tmpIdx;
   int32_t      ret = -1;

   // Find matching entry
   tmpIdx = -1;
   for ( x=0; x < MAX_DMA_DEVICES; x++ ) {
      if (of_node_name_eq(pdev->dev.of_node, RceDevNames[x])) {
         tmpName = RceDevNames[x];
         tmpIdx = x;
         break;
      }
   }

   // Matching device not found
   if ( tmpIdx < 0 ) {
      pr_warn("%s: Probe: Matching device not found: %s.\n", MOD_NAME, pdev->name);
      return(-1);
   }

   // Check that we actually have associated registers.
   res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
   if ( !res ) {
      pr_warn("%s: Probe: Device %s has no associated memory resource\n", MOD_NAME, pdev->name);
      return -ENODEV;
   }

   dev = &gDmaDevices[tmpIdx];

   pr_info("%s: Probe: Using index %i for %s.\n", MOD_NAME, tmpIdx, tmpName);

   // Init structure
   memset(dev, 0, sizeof(struct DmaDevice));
   dev->index = tmpIdx;

   // Create a device name
   strcpy(dev->devName,tmpName);//NOLINT

   // Get Base Address of registers from pci structure.
   dev->baseAddr = res->start;
   dev->baseSize = resource_size(res);

   // Get IRQ from pci_dev structure.
   dev->irq = irq_of_parse_and_map(pdev->dev.of_node, 0);;

   // Set device fields
   dev->device = &(pdev->dev);

   // Map memory now in order to probe
   if ( Dma_MapReg(dev) < 0 ) goto err_post_irq_map;

   // Determine which index to use
   switch (tmpIdx) {
      case 0:
         dev->cfgTxCount = cfgTxCount0;
         dev->cfgRxCount = cfgRxCount0;
         dev->cfgSize    = cfgSize0;
         dev->cfgMode    = cfgMode0;
         break;
      case 1:
         dev->cfgTxCount = cfgTxCount1;
         dev->cfgRxCount = cfgRxCount1;
         dev->cfgSize    = cfgSize1;
         dev->cfgMode    = cfgMode1;
         break;
      case 2:
         dev->cfgTxCount = cfgTxCount2;
         dev->cfgRxCount = cfgRxCount2;
         dev->cfgSize    = cfgSize2;
         dev->cfgMode    = cfgMode2;
         break;
      default:
         goto err_post_mapreg;  // No configuration for this index
   }

   // Instance independent
   dev->cfgCont = 1;

   // Set hardware functions
   // Version 2
   if ( ((ioread32(dev->reg) >> 24) & 0xFF) >= 2 ) {
      dev->hwFunc = &(AxisG2_functions);

   // Version 1
   } else {
      iowrite32(0x1, ((uint8_t *)dev->reg)+0x8);
      if ( ioread32(((uint8_t *)dev->reg)+0x8) != 0x1 ) {
         dev_info(dev->device, "Probe: Empty register space. Exiting\n");
         goto err_post_mapreg;
      }
      dev->hwFunc = &(AxisG1_functions);
   }

   // Coherent
   /* not available on arm64 */
#if !defined( __aarch64__)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 0, 0)
   // arm_coherent_dma_ops was removed with the arm32 dma-direct conversion in
   // Linux 6.0; coherency now comes from the 'dma-coherent' device tree property.
   // Unlike the pre-6.0 branch below, the driver can no longer force coherent
   // DMA ops for the ACP modes, so warn when the device tree does not match.
   dev_info(dev->device, "Probe: Coherent DMA set to %s\n", dev->device->dma_coherent ? "true" : "false");
   if ( ((dev->cfgMode & BUFF_ARM_ACP) || (dev->cfgMode & AXIS2_RING_ACP)) && !dev->device->dma_coherent ) {
      dev_warn(dev->device, "Probe: ACP mode requested (cfgMode=%i) but 'dma-coherent' is not set in the device tree\n", dev->cfgMode);
   }
#else
   if ( (dev->cfgMode & BUFF_ARM_ACP) || (dev->cfgMode & AXIS2_RING_ACP) ) {
      set_dma_ops(&pdev->dev, &arm_coherent_dma_ops);
      dev_info(dev->device, "Probe: Set COHERENT DMA =%i\n", dev->cfgMode);
   }
#endif
#endif
   // Call common dma init function. Its early failure paths (chrdev, class,
   // device, proc) do not unmap the registers, so always unwind through
   // err_post_mapreg; Dma_UnmapReg is idempotent, so a double call is harmless.
   if ( Dma_Init(dev) < 0 ) goto err_post_mapreg;

   // Count the device only once it is fully initialized, so that Dma_Init's
   // cleanup_class_create (gDmaDevCount == 0) can destroy the class on failure
   gDmaDevCount++;
   return 0;

err_post_mapreg:
   Dma_UnmapReg(dev);
err_post_irq_map:
   irq_dispose_mapping(dev->irq);
   memset(dev, 0, sizeof(*dev));
   return ret;
}


// Cleanup device
#if PLATREMOVE_RETURNS_INT
int Rce_Remove(struct platform_device *pdev) {
#else
void Rce_Remove(struct platform_device *pdev) {
#endif
   int32_t      x;
   int32_t      tmpIdx;
   uint32_t     irq;

   struct DmaDevice *dev = NULL;

   pr_info("%s: Remove: Remove called.\n", MOD_NAME);

   // Find matching entry
   tmpIdx = -1;
   for ( x=0; x < MAX_DMA_DEVICES; x++ ) {
      if (of_node_name_eq(pdev->dev.of_node, RceDevNames[x])) {
         tmpIdx = x;
         break;
      }
   }

   // Matching device not found
   if ( tmpIdx < 0 ) {
      pr_info("%s: Remove: Matching device not found.\n", MOD_NAME);
#if PLATREMOVE_RETURNS_INT
      return(-1);
#else
      return;
#endif
   }
   dev = &gDmaDevices[tmpIdx];

   // Decrement count
   gDmaDevCount--;

   // Dma_Clean zeroes the device structure, so save the virq first
   irq = dev->irq;

   // Call common dma clean function
   Dma_Clean(dev);

   // Release the virq mapping created in Rce_Probe (no-op for irq 0)
   irq_dispose_mapping(irq);
   pr_info("%s: Remove: Driver is unloaded.\n", MOD_NAME);
#if PLATREMOVE_RETURNS_INT
   return(0);
#endif
}

// Parameters
module_param(cfgTxCount0, int, 0);
MODULE_PARM_DESC(cfgTxCount0, "TX buffer count");

module_param(cfgTxCount1, int, 0);
MODULE_PARM_DESC(cfgTxCount1, "TX buffer count");

module_param(cfgTxCount2, int, 0);
MODULE_PARM_DESC(cfgTxCount2, "TX buffer count");

module_param(cfgRxCount0, int, 0);
MODULE_PARM_DESC(cfgRxCount0, "RX buffer count");

module_param(cfgRxCount1, int, 0);
MODULE_PARM_DESC(cfgRxCount1, "RX buffer count");

module_param(cfgRxCount2, int, 0);
MODULE_PARM_DESC(cfgRxCount2, "RX buffer count");

module_param(cfgSize0, int, 0);
MODULE_PARM_DESC(cfgSize0, "RX/TX buffer size");

module_param(cfgSize1, int, 0);
MODULE_PARM_DESC(cfgSize1, "RX/TX buffer size");

module_param(cfgSize2, int, 0);
MODULE_PARM_DESC(cfgSize2, "RX/TX buffer size");

module_param(cfgMode0, int, 0);
MODULE_PARM_DESC(cfgMode0, "RX buffer mode");

module_param(cfgMode1, int, 0);
MODULE_PARM_DESC(cfgMode1, "RX buffer mode");

module_param(cfgMode2, int, 0);
MODULE_PARM_DESC(cfgMode2, "RX buffer mode");

