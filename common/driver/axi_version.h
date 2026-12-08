/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 *    Provides access and utility functions for the AXI version register space.
 *    This header file defines the structure and prototypes for managing and
 *    interacting with AXI version data.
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

#ifndef __AXI__VERSION_H__
#define __AXI__VERSION_H__

#include <linux/types.h>
#include <dma_common.h>
#include <AxiVersion.h>

// Dword offset relative to the start of userValues
static const int AxiVersion_Usr_XilDevice_Offset = 0x3;
static const int AxiVersion_Usr_HardwareType_Offset = 0x9;
static const int AxiVersion_Usr_MemoryMapVer_Offset = 0x3F;

// userValues[AxiVersion_Usr_XilDevice_Offset] values, set by XIL_DEVICE_G
enum AxiVersion_XilDevice {
   AxiVersion_XilDevice_Ultrascale     = 0x0,  // XIL_DEVICE_G = "ULTRASCALE"
   AxiVersion_XilDevice_7Series        = 0x1,  // XIL_DEVICE_G = "7SERIES"
   AxiVersion_XilDevice_UltrascalePlus = 0x2,  // XIL_DEVICE_G = "ULTRASCALE_PLUS"
   AxiVersion_XilDevice_Versal         = 0x3,  // XIL_DEVICE_G = "VERSAL"
};

/**
 * struct AxiVersion_Reg - AXI Version register space
 * @firmwareVersion: Firmware version number
 * @scratchPad: General purpose scratch pad register
 * @upTimeCount: Seconds since the FPGA left reset (incremented at 1 Hz)
 * @spareA: Reserved space
 * @haltReload: Halt and reload signal control
 * @fpgaReload: FPGA reload signal control
 * @fpgaReloadAddr: FPGA reload address
 * @userReset: User reset control
 * @spareB: Reserved space
 * @fdValue: 64-bit DS2411 silicon serial number (zero when the core is not instantiated)
 * @spareC: Reserved space
 * @userValues: User definable register space
 * @deviceId: Device identification register
 * @spareD: Reserved space
 * @gitHash: GIT hash value for the firmware build
 * @spareE: Reserved space
 * @dnaValue: Device DNA value
 * @spareF: Reserved space
 * @buildString: Firmware build string
 */
struct AxiVersion_Reg {
   uint32_t firmwareVersion;   // 0x0000
   uint32_t scratchPad;        // 0x0004
   uint32_t upTimeCount;       // 0x0008

   uint32_t spareA[61];        // 0x000C - 0x00FC

   uint32_t haltReload;        // 0x0100
   uint32_t fpgaReload;        // 0x0104
   uint32_t fpgaReloadAddr;    // 0x0108
   uint32_t userReset;         // 0x010C

   uint32_t spareB[124];       // 0x0110 - 0x02fC

   uint32_t fdValue[2];        // 0x0300 - 0x0304

   uint32_t spareC[62];        // 0x0308 - 0x03FC

   uint32_t userValues[64];    // 0x0400 - 0x04FC
   uint32_t deviceId;          // 0x0500

   uint32_t spareD[63];        // 0x0504 - 0x05FC

   uint32_t gitHash[40];       // 0x0600 - 0x069C

   uint32_t spareE[24];        // 0x06A0 - 0x06FC

   uint32_t dnaValue[4];       // 0x0700 - 0x070C

   uint32_t spareF[60];        // 0x0710 - 0x07FC

   uint32_t buildString[64];   // 0x0800 - 0x08FC
};

// Function prototypes
int32_t AxiVersion_Get(struct DmaDevice *dev, __iomem void *base, uint64_t arg);
void AxiVersion_Read(struct DmaDevice *dev, __iomem void *base, struct AxiVersion *aVer);
void AxiVersion_Show(struct seq_file *s, struct DmaDevice *dev, struct AxiVersion *aVer);
void AxiVersion_SetUserReset(__iomem void *base, bool state);
uint32_t AxiVersion_GetUpTime(__iomem void *base);

#endif  // __AXI__VERSION_H__
