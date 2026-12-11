/**
 *-----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 *-----------------------------------------------------------------------------
 * Description:
 *    This file implements a Linux kernel driver for managing DMA (Direct Memory Access)
 *    operations via AXI (Advanced eXtensible Interface) Stream interfaces. It supports
 *    the initialization, configuration, and runtime management of DMA transfers between
 *    AXI Stream peripherals and system memory, optimizing data handling for high-speed
 *    data acquisition and processing systems.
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

#include <axistreamdma.h>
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

#ifndef DMA_TX_BUFF_COUNT
#define DMA_TX_BUFF_COUNT 128
#endif

#ifndef DMA_RX_BUFF_COUNT
#define DMA_RX_BUFF_COUNT 128
#endif

#ifndef DMA_BUFF_SIZE
#define DMA_BUFF_SIZE 2097152
#endif

/* Transmission buffer count configurations */
int cfgTxCount0 = DMA_TX_BUFF_COUNT;
int cfgTxCount1 = 8;
int cfgTxCount2 = 8;

/* Reception buffer count configurations */
int cfgRxCount0 = DMA_RX_BUFF_COUNT;
int cfgRxCount1 = 8;
int cfgRxCount2 = 8;

/* Buffer size configurations (in bytes) */
int cfgSize0    = DMA_BUFF_SIZE;
int cfgSize1    = 4096;
int cfgSize2    = 4096;

/* Operational mode configurations */
int cfgMode0    = BUFF_COHERENT;
int cfgMode1    = BUFF_COHERENT;
int cfgMode2    = BUFF_ARM_ACP | AXIS2_RING_ACP;

/**
 * Global DMA device array
 * An array of `DmaDevice` structures representing the DMA devices managed by this driver.
 * The size of the array is determined by the `MAX_DMA_DEVICES` constant.
 */
struct DmaDevice gDmaDevices[MAX_DMA_DEVICES];

/**
 * DMA Device Names
 * An array of strings containing the names of the DMA devices. These names are used
 * for identification and management of devices within the driver.
 */
const char *RceDevNames[MAX_DMA_DEVICES] = {
   "axi_stream_dma_0",
   "axi_stream_dma_1",
   "axi_stream_dma_2",
   "axi_stream_dma_3",
};

/* Module metadata */
#define MOD_NAME "axi_stream_dma"  ///< Module name

MODULE_AUTHOR("Ryan Herbst");  ///< Module author
MODULE_DESCRIPTION("AXI Stream DMA driver. V6");  ///< Module description
MODULE_LICENSE("GPL");  ///< Module license

/**
 * Rce_runtime_suspend - Suspend routine for runtime power management.
 *
 * This function is intended to be invoked by the runtime power management
 * framework when the device is being suspended. It should encapsulate any
 * hardware-specific logic required to safely bring the device into a low-power
 * state. Currently, this function does not implement device-specific actions
 * and simply returns success.
 *
 * @dev: Device structure representing the DMA device.
 * @return: Always returns 0, indicating success.
 */
static int Rce_runtime_suspend(struct device *dev) {
   // Currently, there are no device-specific suspend actions required.
   // Placeholder for implementing suspend logic specific to the device.
   return 0;
}

/**
 * Rce_runtime_resume - Resume routine for runtime power management.
 *
 * This function is designed to be called by the runtime power management
 * framework when the device is transitioning back to its active state from
 * suspension. It should encompass any hardware-specific logic needed to
 * reinitialize the device and restore its operational state. Currently, this
 * function does not perform any device-specific actions and merely returns
 * success, serving as a placeholder for future implementation.
 *
 * @dev: Device structure representing the DMA device.
 * @return: Always returns 0, indicating success.
 */
static int Rce_runtime_resume(struct device *dev) {
   // Currently, no device-specific resume actions are required.
   // Placeholder for future implementation of resume logic specific to the device.
   return 0;
}

/**
 * Rce_Dma_pm_ops - Power management operations structure.
 *
 * This structure defines the runtime power management callbacks for the DMA
 * device. It specifies the functions to be called during suspend and resume
 * phases of the runtime power management. The NULL argument for the idle
 * function indicates that no specific action is required during the idle phase.
 *
 * The use of SET_RUNTIME_PM_OPS macro simplifies the assignment of the
 * suspend, resume, and idle callbacks within the device's power management
 * operations structure.
 */
static const struct dev_pm_ops Rce_Dma_pm_ops = {
   .runtime_suspend = Rce_runtime_suspend,
   .runtime_resume  = Rce_runtime_resume,
   .runtime_idle    = NULL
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
      .pm = &Rce_Dma_pm_ops,
      .of_match_table = of_match_ptr(Rce_DmaMatch),
   },
};

module_platform_driver(Rce_DmaPdrv);

/**
 * Rce_Probe - Initializes the DMA device upon detection.
 *
 * This function gets called by the Linux kernel upon finding a platform device
 * that matches the driver's device ID table. It handles the device's initialization
 * by allocating necessary resources, registering the device, and setting up DMA
 * configurations. It locates the appropriate device instance based on its name,
 * initializes the device structure, maps device memory regions, and sets up DMA
 * parameters accordingly.
 *
 * @pdev: The platform device structure representing the DMA device.
 * @return: 0 on success, or a negative error code on failure.
 */
int Rce_Probe(struct platform_device *pdev) {
   struct DmaDevice *dev;
   struct resource *res;
   int32_t x;
   const char *tmpName = NULL;
   int32_t tmpIdx;
   uint32_t dmaVer;
   int32_t ret = -1;

   // Search for a matching device name in the predefined device names list
   tmpIdx = -1;
   for (x = 0; x < MAX_DMA_DEVICES; x++) {
      if (of_node_name_eq(pdev->dev.of_node, RceDevNames[x])) {
         tmpName = RceDevNames[x];
         tmpIdx = x;
         break;
      }
   }

   // Log warning and exit if no matching device is found
   if (tmpIdx < 0) {
      pr_warn("%s: Probe: Matching device not found: %s.\n", MOD_NAME, pdev->name);
      return -1;
   }

   // Check that we actually have associated registers.
   res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
   if ( !res ) {
      pr_warn("%s: Probe: Device %s has no associated memory resource\n", MOD_NAME, pdev->name);
      return -ENODEV;
   }

   // Select the device structure for the found device
   dev = &gDmaDevices[tmpIdx];
   pr_info("%s: Probe: Using index %i for %s.\n", MOD_NAME, tmpIdx, tmpName);

   // Initialize the device structure to zeros
   memset(dev, 0, sizeof(struct DmaDevice));
   dev->index = tmpIdx;

   // Copy the device name to the device structure
   if (strscpy(dev->devName, tmpName, sizeof(dev->devName)) < 0) {
      pr_err("%s: Probe: Source string too long for destination: %s.\n", MOD_NAME, tmpName);
      return -1;
   }

   // Retrieve the base address and size of the device's memory from the platform device
   dev->baseAddr = res->start;
   dev->baseSize = resource_size(res);

   // Obtain the device's IRQ number from the platform device
   dev->irq = irq_of_parse_and_map(pdev->dev.of_node, 0);

   // Set additional device fields
   dev->device = &(pdev->dev);

   // Map device memory to enable probing
   if (Dma_MapReg(dev) < 0) goto err_post_irq_map;

   // Configure device settings based on the selected index
   switch (tmpIdx) {
      case 0:
         dev->cfgTxCount = cfgTxCount0;
         dev->cfgRxCount = cfgRxCount0;
         dev->cfgSize = cfgSize0;
         dev->cfgMode = cfgMode0;
         break;
      case 1:
         dev->cfgTxCount = cfgTxCount1;
         dev->cfgRxCount = cfgRxCount1;
         dev->cfgSize = cfgSize1;
         dev->cfgMode = cfgMode1;
         break;
      case 2:
         dev->cfgTxCount = cfgTxCount2;
         dev->cfgRxCount = cfgRxCount2;
         dev->cfgSize = cfgSize2;
         dev->cfgMode = cfgMode2;
         break;
      default:
         goto err_post_mapreg;  // Invalid index
   }

   // Instance-independent configuration
   dev->cfgCont = 1;

   // Read the DMA version (AxiStreamDmaV2Desc.vhd offset 0x000, bits [31:24]).
   //
   // Version 0 means "no DMA in this design", and stopping here is intentional.
   // This driver serves the ZynqMP/RFSoC SoC cores (AxiSocUltraPlusDma.vhd in
   // axi-soc-ultra-plus-core), which either instantiate AxiStreamDmaV2 or, when
   // built with DMA_ENABLED_G = false, terminate this AXI-Lite slave so that
   // every read returns 0. Decline to bind without failing the module load or
   // the rest of the boot, and leave the register space untouched.
   //
   // Do not relax this check to detect an AxiStreamDma v1 (Gen1) engine. A v1
   // engine has its 1-bit rxEnable at offset 0x000, so it also reads 0 in bits
   // [31:24] and cannot be told apart from a design with no DMA by the version
   // field. Telling them apart needs the speculative write and read-back at
   // offset 0x8 below, which this check exists to avoid on a design with no
   // DMA. Those SoC cores have no v1 engine, so nothing is lost; hardware that
   // does have one (RCE) is served by rce_stream, which has no such check.
   dmaVer = (readl(dev->reg) >> 24) & 0xFF;

   if (dmaVer == 0) {
      pr_info("%s: Probe: No DMA present (version 0); skipping %s.\n", MOD_NAME, tmpName);
      ret = -ENODEV;
      goto err_post_mapreg;
   }

   // Determine hardware functions based on the device version
   if (dmaVer >= 2) {
      dev->hwFunc = &(AxisG2_functions);
   } else {
      // Legacy Gen1 probe, reached for version 1 only (version 0 returned
      // above). No firmware reports version 1, so this branch does not run
      // on the SoC cores this driver serves.
      writel(0x1, ((uint8_t *)dev->reg) + 0x8);
      if (readl(((uint8_t *)dev->reg) + 0x8) != 0x1) {
         pr_info("%s: Probe: Empty register space. Exiting.\n", MOD_NAME);
         goto err_post_mapreg;
      }
      dev->hwFunc = &(AxisG1_functions);
   }

   // Check for coherent DMA mode and set if not on arm64
#if !defined(__aarch64__)
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 0, 0)
   // For recent versions of the kernel, coherent dma is now inferred by
   // presence of the 'dma-coherent' attribute in the device tree.
   // Print a message indicating whether this attribute was found and coherent
    // dma is enabled.
   pr_info("%s: Probe: Coherent DMA set to %s\n", MOD_NAME, dev->device->dma_coherent ? "true" : "false");
   // Unlike the pre-6.0 branch below, the driver can no longer force coherent
   // DMA ops for the ACP modes, so warn when the device tree does not match.
   if (((dev->cfgMode & BUFF_ARM_ACP) || (dev->cfgMode & AXIS2_RING_ACP)) && !dev->device->dma_coherent) {
      pr_warn("%s: Probe: ACP mode requested (cfgMode=%i) but 'dma-coherent' is not set in the device tree\n", MOD_NAME, dev->cfgMode);
   }
#else
   if ((dev->cfgMode & BUFF_ARM_ACP) || (dev->cfgMode & AXIS2_RING_ACP)) {
      // Set DMA operations to coherent if supported
      set_dma_ops(&pdev->dev, &arm_coherent_dma_ops);
      pr_info("%s: Probe: Set COHERENT DMA =%i\n", MOD_NAME, dev->cfgMode);
   }
#endif
#endif

   // Initialize DMA and check for success. Dma_Init's late
   // failure paths unwind via Dma_UnmapReg, but its early
   // paths (chrdev/class/device/proc) do NOT — so we must
   // always route through err_post_mapreg. Dma_UnmapReg is
   // idempotent, so a double call is harmless.
   if (Dma_Init(dev) < 0)
      goto err_post_mapreg;

   // Successful DMA initialization increments device count
   gDmaDevCount++;

   // Enable runtime power management for the device
   pm_runtime_enable(&pdev->dev);

   // Return success
   return 0;

err_post_mapreg:
   Dma_UnmapReg(dev);
err_post_irq_map:
   irq_dispose_mapping(dev->irq);
   memset(dev, 0, sizeof(*dev));
   return ret;
}

/**
 * Rce_Remove - Clean up resources upon removal of the DMA device.
 *
 * This function is invoked when a DMA device is detached from the system.
 * It performs necessary cleanup operations such as disabling the device's
 * power management, decrementing the global device count, and invoking
 * the common DMA cleanup function. Additionally, it logs the removal
 * process for debugging and auditing purposes.
 *
 * @pdev: Platform device structure representing the DMA device.
 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
void Rce_Remove(struct platform_device *pdev) {
#else
int Rce_Remove(struct platform_device *pdev) {
#endif
   int32_t x;
   int32_t tmpIdx;
   unsigned int irq_to_dispose;
   struct DmaDevice *dev = NULL;

   pr_info("%s: Remove: Removal process initiated.\n", MOD_NAME);

   // Disable runtime power management before removing the device
   pm_runtime_disable(&pdev->dev);

   // Search for the matching device entry in the global device list
   tmpIdx = -1;
   for (x = 0; x < MAX_DMA_DEVICES; x++) {
      if (of_node_name_eq(pdev->dev.of_node, RceDevNames[x])) {
         tmpIdx = x;
         break;
      }
   }

   // Exit if no matching device is found
   if (tmpIdx < 0) {
      pr_info("%s: Remove: No matching device found.\n", MOD_NAME);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
      return -1;
#else
      return;
#endif
   }

   // Retrieve the device structure and update the global device count
   dev = &gDmaDevices[tmpIdx];
   gDmaDevCount--;

   // Save the virtual IRQ before Dma_Clean zeros the device struct.
   irq_to_dispose = dev->irq;

   // Invoke common cleanup operations for the DMA device
   Dma_Clean(dev);

   // Release the virtual-IRQ mapping created in Rce_Probe.
   // irq_dispose_mapping(0) is a no-op, so this is safe even if no IRQ was mapped.
   irq_dispose_mapping(irq_to_dispose);

   pr_info("%s: Remove: Device removal completed.\n", MOD_NAME);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
   return 0;
#endif
}

/**
 * module_param - Macro to declare kernel parameters
 * @param: the name of the parameter
 * @type: the C type of the parameter
 * @perm: the permissions on the corresponding sysfs entry
 *
 * This section declares kernel module parameters and their descriptions.
 * These parameters allow configuration of TX and RX buffer counts and sizes,
 * as well as buffer modes, which can be adjusted at module load time.
 */

// TX buffer count parameters for different channels
module_param(cfgTxCount0, int, 0);
MODULE_PARM_DESC(cfgTxCount0, "TX buffer count for channel 0.");
module_param(cfgTxCount1, int, 0);
MODULE_PARM_DESC(cfgTxCount1, "TX buffer count for channel 1.");
module_param(cfgTxCount2, int, 0);
MODULE_PARM_DESC(cfgTxCount2, "TX buffer count for channel 2.");

// RX buffer count parameters for different channels
module_param(cfgRxCount0, int, 0);
MODULE_PARM_DESC(cfgRxCount0, "RX buffer count for channel 0.");
module_param(cfgRxCount1, int, 0);
MODULE_PARM_DESC(cfgRxCount1, "RX buffer count for channel 1.");
module_param(cfgRxCount2, int, 0);
MODULE_PARM_DESC(cfgRxCount2, "RX buffer count for channel 2.");

// RX/TX buffer size parameters for different channels
module_param(cfgSize0, int, 0);
MODULE_PARM_DESC(cfgSize0, "RX/TX buffer size for channel 0.");
module_param(cfgSize1, int, 0);
MODULE_PARM_DESC(cfgSize1, "RX/TX buffer size for channel 1.");
module_param(cfgSize2, int, 0);
MODULE_PARM_DESC(cfgSize2, "RX/TX buffer size for channel 2.");

// RX buffer mode parameters for different channels
module_param(cfgMode0, int, 0);
MODULE_PARM_DESC(cfgMode0, "RX buffer mode for channel 0.");
module_param(cfgMode1, int, 0);
MODULE_PARM_DESC(cfgMode1, "RX buffer mode for channel 1.");
module_param(cfgMode2, int, 0);
MODULE_PARM_DESC(cfgMode2, "RX buffer mode for channel 2.");
