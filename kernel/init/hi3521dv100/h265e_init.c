// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3521d_h265e.ko (Hi3521DV100_SDK_V2.0.4.0), relinked from
 * obj/hi3521dv100/h265e.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3521d_h265e_init(void);
extern void _hi3521d_h265e_exit(void);

static int __init h265e_mod_init(void)
{
	return _hi3521d_h265e_init();
}

static void __exit h265e_mod_exit(void)
{
	_hi3521d_h265e_exit();
}

module_init(h265e_mod_init);
module_exit(h265e_mod_exit);
/* The license hi3521d_h265e.ko declares. */
MODULE_LICENSE("Proprietary");
