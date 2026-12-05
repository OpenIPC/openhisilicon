// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3536c_adec.ko (Hi3536CV100_SDK_V1.0.4.0), relinked from
 * obj/hi3536cv100/adec.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3536c_adec_init(void);
extern void _hi3536c_adec_exit(void);

static int __init adec_mod_init(void)
{
	return _hi3536c_adec_init();
}

static void __exit adec_mod_exit(void)
{
	_hi3536c_adec_exit();
}

module_init(adec_mod_init);
module_exit(adec_mod_exit);
/* The license hi3536c_adec.ko declares. */
MODULE_LICENSE("Proprietary");
