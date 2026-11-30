// SPDX-License-Identifier: GPL-2.0
/*
 * Entry points for the vendor hi3521d_aio.ko (Hi3521DV100_SDK_V2.0.4.0), relinked from
 * obj/hi3521dv100/aio.o (see scripts/ko2obj.sh). The blob keeps its own
 * EXPORT_SYMBOLs and module_params, so nothing is re-declared here.
 */
#include <linux/module.h>

extern int _hi3521d_aio_init(void);
extern void _hi3521d_aio_exit(void);

static int __init aio_mod_init(void)
{
	return _hi3521d_aio_init();
}

static void __exit aio_mod_exit(void)
{
	_hi3521d_aio_exit();
}

module_init(aio_mod_init);
module_exit(aio_mod_exit);
/* The license hi3521d_aio.ko declares. */
MODULE_LICENSE("Proprietary");
