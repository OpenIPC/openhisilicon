/* SPDX-License-Identifier: GPL-2.0 */
/*
 * abi49.h -- what cv200_shim.c uses from the 4.9 ABI bridge (abi49.c).
 * Only meaningful when building for a kernel other than the SDK's 4.9.
 */
#ifndef OSAL_V2_SHIM_ABI49_H
#define OSAL_V2_SHIM_ABI49_H

#include <linux/types.h>
/* Translate a blob's 4.9 gfp_t (only cv200_shim.c's allocators use it). */
gfp_t hi49_gfp(u32 flags49);

struct ctl_table_header;
/* Register a blob's 4.9 ctl_table tree (cv200_shim.c's sysctl exports). */
struct ctl_table_header *hi49_register_sysctl(const char *path,
					      const void *table49);

/* Register the module notifier (4.9 thread_info for blob init). */
int hi49_init(void);

#endif
