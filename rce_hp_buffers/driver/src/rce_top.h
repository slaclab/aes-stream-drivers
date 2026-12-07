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
#ifndef __RCE_TOP_H__
#define __RCE_TOP_H__

#include <linux/types.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/version.h>

// The RCE modules require Linux 5.0 or newer (minimum raised in the 8.0.0
// release). Older kernels lack of_node_name_eq() and the 5.x DMA API, and
// compatibility shims for them are not accepted.
#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 0, 0)
#error "rce_hp_buffers requires Linux 5.0 or newer (minimum raised in the 8.0.0 release)"
#endif

#define MAX_DMA_DEVICES 1

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
#define PLATREMOVE_RETURNS_INT 1
#else
#define PLATREMOVE_RETURNS_INT 0
#endif

// Create and init device
int Rce_Probe(struct platform_device *pdev);

// Cleanup device
#if PLATREMOVE_RETURNS_INT
int Rce_Remove(struct platform_device *pdev);
#else
void Rce_Remove(struct platform_device *pdev);
#endif

#endif

