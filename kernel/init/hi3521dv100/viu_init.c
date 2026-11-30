// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3521d_viu.ko (Hi3521DV100_SDK_V2.0.4.0), relinked from
 * obj/hi3521dv100/viu.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3521d_viu_init(void);
extern void _hi3521d_viu_exit(void);

static int __init viu_mod_init(void)
{
	return _hi3521d_viu_init();
}

static void __exit viu_mod_exit(void)
{
	_hi3521d_viu_exit();
}

module_init(viu_mod_init);
module_exit(viu_mod_exit);
/* The license hi3521d_viu.ko declares. */
MODULE_LICENSE("Proprietary");
