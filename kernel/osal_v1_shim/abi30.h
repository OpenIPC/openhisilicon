/* SPDX-License-Identifier: GPL-2.0 */
/*
 * abi30.h -- what cv100_shim.c uses from the 3.0 ABI bridge (abi30.c).
 * Only meaningful when building for a kernel other than the SDK's 3.0.8.
 */
#ifndef OSAL_V1_SHIM_ABI30_H
#define OSAL_V1_SHIM_ABI30_H

#include <linux/types.h>

struct ctl_table_header;
struct work_struct;

gfp_t hi30_gfp(u32 flags30);
struct ctl_table_header *hi30_register_sysctl(const char *path,
					      const void *table30);
void hi30_work_prepare(struct work_struct *work);
struct file;
struct file *hi30_real_file(void *file30);
int hi30_init(void);

#endif
