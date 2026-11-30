// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3521a_ive.ko (Hi3521A_SDK_V1.0.5.0), relinked
 * from obj/hi3521a/ive.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3521a_ive_init(void);
extern void _hi3521a_ive_exit(void);

static int __init ive_mod_init(void)
{
	return _hi3521a_ive_init();
}

static void __exit ive_mod_exit(void)
{
	_hi3521a_ive_exit();
}

module_init(ive_mod_init);
module_exit(ive_mod_exit);
/* The license hi3521a_ive.ko declares. */
MODULE_LICENSE("Proprietary");
