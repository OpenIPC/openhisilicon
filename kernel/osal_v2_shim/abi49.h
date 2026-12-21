/* SPDX-License-Identifier: GPL-2.0 */
/*
 * abi49.h -- what himedia needs from the 4.9 ABI bridge in open_v2_shim.
 * Only meaningful when building for a kernel other than the SDK's 4.9;
 * see abi49.c.
 */
#ifndef OSAL_V2_SHIM_ABI49_H
#define OSAL_V2_SHIM_ABI49_H

struct file_operations;
struct module;

/* A modern file_operations that forwards to a blob's 4.9 one. */
const struct file_operations *hi49_fops(const void *fops49);

/* Register a blob's 4.9 struct platform_driver. */
int hi49_platform_driver_register(void *drv49, struct module *owner);
void hi49_platform_driver_unregister(void *drv49);

#include <linux/types.h>
/* Translate a blob's 4.9 gfp_t (only cv200_shim.c's allocators use it). */
gfp_t hi49_gfp(u32 flags49);

struct ctl_table_header;
/* Register a blob's 4.9 ctl_table tree (cv200_shim.c's sysctl exports). */
struct ctl_table_header *hi49_register_sysctl(const char *path,
					      const void *table49);

#endif
