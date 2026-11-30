// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi_base.ko (Hi3521DV100_SDK_V2.0.4.0), relinked from
 * obj/hi3521dv100/base.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3521d_base_init(void);
extern void _hi3521d_base_exit(void);

static int __init base_mod_init(void)
{
	return _hi3521d_base_init();
}

static void __exit base_mod_exit(void)
{
	_hi3521d_base_exit();
}

module_init(base_mod_init);
module_exit(base_mod_exit);
/* The license hi_base.ko declares. */
MODULE_LICENSE("Proprietary");
