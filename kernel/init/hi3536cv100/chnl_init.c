// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3536c_chnl.ko (Hi3536CV100_SDK_V1.0.4.0), relinked from
 * obj/hi3536cv100/chnl.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3536c_chnl_init(void);
extern void _hi3536c_chnl_exit(void);

static int __init chnl_mod_init(void)
{
	return _hi3536c_chnl_init();
}

static void __exit chnl_mod_exit(void)
{
	_hi3536c_chnl_exit();
}

module_init(chnl_mod_init);
module_exit(chnl_mod_exit);
/* The license hi3536c_chnl.ko declares. */
MODULE_LICENSE("Proprietary");
