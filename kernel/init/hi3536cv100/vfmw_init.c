// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3536c_vfmw.ko (Hi3536CV100_SDK_V1.0.4.0), relinked from
 * obj/hi3536cv100/vfmw.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3536c_vfmw_init(void);
extern void _hi3536c_vfmw_exit(void);

static int __init vfmw_mod_init(void)
{
	return _hi3536c_vfmw_init();
}

static void __exit vfmw_mod_exit(void)
{
	_hi3536c_vfmw_exit();
}

module_init(vfmw_mod_init);
module_exit(vfmw_mod_exit);
/* hi3536c_vfmw.ko declares no license (its .modinfo has none); closed code, so
 * say so rather than leave modpost to warn about it. */
MODULE_LICENSE("Proprietary");
