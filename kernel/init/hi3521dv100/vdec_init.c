// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3521d_vdec.ko (Hi3521DV100_SDK_V2.0.4.0), relinked from
 * obj/hi3521dv100/vdec.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3521d_vdec_init(void);
extern void _hi3521d_vdec_exit(void);

static int __init vdec_mod_init(void)
{
	return _hi3521d_vdec_init();
}

static void __exit vdec_mod_exit(void)
{
	_hi3521d_vdec_exit();
}

module_init(vdec_mod_init);
module_exit(vdec_mod_exit);
/* hi3521d_vdec.ko declares no license (its .modinfo has none); closed code, so
 * say so rather than leave modpost to warn about it. */
MODULE_LICENSE("Proprietary");
