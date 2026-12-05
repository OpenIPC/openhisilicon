// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3536c_venc.ko (Hi3536CV100_SDK_V1.0.4.0), relinked from
 * obj/hi3536cv100/venc.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3536c_venc_init(void);
extern void _hi3536c_venc_exit(void);

static int __init venc_mod_init(void)
{
	return _hi3536c_venc_init();
}

static void __exit venc_mod_exit(void)
{
	_hi3536c_venc_exit();
}

module_init(venc_mod_init);
module_exit(venc_mod_exit);
/* The license hi3536c_venc.ko declares. */
MODULE_LICENSE("Proprietary");
