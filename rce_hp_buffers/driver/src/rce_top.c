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
#include <rce_hp.h>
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

// Init Configuration values
int cfgCount = 1000;
int cfgSize  = 4096*4;

struct DmaDevice gDmaDevices[MAX_DMA_DEVICES];

// Tables of device names
const char * RceDevNames[MAX_DMA_DEVICES] = { "rce_hp_0" };

// Module Name
#define MOD_NAME "rce_hp"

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
      return -1;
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

   // No IRQ
   dev->irq = 0;

   // Set device fields
   dev->device = &(pdev->dev);

   // Setup config
   dev->cfgTxCount = 0;
   dev->cfgRxCount = cfgCount;
   dev->cfgSize    = cfgSize;
   dev->cfgMode    = BUFF_COHERENT;

   // Set hardware functions
   dev->hwFunc = &(RceHp_functions);

   // Call common dma init function. Count the device only on success so that
   // Dma_Init's cleanup_class_create (gDmaDevCount == 0) can destroy the class;
   // otherwise a failed init leaves the class registered and the next insmod
   // fails with -EEXIST.
   if ( Dma_Init(dev) < 0 ) return -1;
   gDmaDevCount++;
   return 0;
}


// Cleanup device
#if PLATREMOVE_RETURNS_INT
int Rce_Remove(struct platform_device *pdev) {
#else
void Rce_Remove(struct platform_device *pdev) {
#endif
   int32_t      x;
   int32_t      tmpIdx;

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

   // Call common dma init function
   Dma_Clean(dev);
   pr_info("%s: Remove: Driver is unloaded.\n", MOD_NAME);
#if PLATREMOVE_RETURNS_INT
   return(0);
#endif
}

// Parameters
module_param(cfgCount, int, 0);
MODULE_PARM_DESC(cfgCount, "Buffer count");

module_param(cfgSize, int, 0);
MODULE_PARM_DESC(cfgSize, "Buffer size");

