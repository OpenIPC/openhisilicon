// SPDX-License-Identifier: GPL-2.0
/*
 * abi318.c -- what the hi3519v101 vendor blobs need translated to run on a
 * newer kernel: their platform drivers and their register mappings.
 *
 * The blobs (kernel/obj/hi3519v101/) are finished 3.18.20 modules. They reach
 * most of the kernel through OSAL, which passes no kernel structures, but
 * they hand it 3.18's struct platform_driver as it is. 4.2 put probe_type in
 * front of of_match_table, so a newer kernel takes the next member for the
 * match table and oopses in platform_match() on the first device it compares.
 *
 * The blobs are relinked (blob_relink.kbuild, BLOB_REDEFINE) to call hi318_*
 * instead, which registers a driver of this kernel's layout with the blob's
 * handlers. Those get the real platform_device: they only read it through
 * OSAL and platform_get_*().
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)

/* 3.18.20 include/linux/device.h and platform_device.h, 32-bit ARM */
struct device_driver_318 {
	const char *name;
	void *bus;
	struct module *owner;
	const char *mod_name;
	bool suppress_bind_attrs;
	const struct of_device_id *of_match_table;
	void *acpi_match_table;
	void *ops[5];		/* probe, remove, shutdown, suspend, resume */
	void *groups;
	const struct dev_pm_ops *pm;
	void *p;
};

struct platform_driver_318 {
	int (*probe)(struct platform_device *);
	int (*remove)(struct platform_device *);
	void (*shutdown)(struct platform_device *);
	int (*suspend)(struct platform_device *, pm_message_t state);
	int (*resume)(struct platform_device *);
	struct device_driver_318 driver;
	const struct platform_device_id *id_table;
	bool prevent_deferred_probe;
};

static_assert(offsetof(struct platform_driver_318, driver.of_match_table) == 40);
static_assert(offsetof(struct platform_driver_318, id_table) == 80);

struct hi318_pdrv {
	struct list_head node;
	struct platform_driver_318 *old;
	struct platform_driver pd;
};

static LIST_HEAD(hi318_pdrvs);
static DEFINE_MUTEX(hi318_lock);

int hi318___platform_driver_register(struct platform_driver_318 *old,
				     struct module *owner)
{
	struct hi318_pdrv *p = kzalloc(sizeof(*p), GFP_KERNEL);
	int ret;

	if (!p)
		return -ENOMEM;
	p->old = old;
	p->pd.probe = old->probe;
	/* 3.18's remove returns int; nothing reads it on ARM's AAPCS. */
	p->pd.remove = (void *)old->remove;
	p->pd.shutdown = old->shutdown;
	p->pd.suspend = old->suspend;
	p->pd.resume = old->resume;
	p->pd.id_table = old->id_table;
	p->pd.prevent_deferred_probe = old->prevent_deferred_probe;
	p->pd.driver.name = old->driver.name;
	p->pd.driver.mod_name = old->driver.mod_name;
	p->pd.driver.suppress_bind_attrs = old->driver.suppress_bind_attrs;
	p->pd.driver.of_match_table = old->driver.of_match_table;
	p->pd.driver.pm = old->driver.pm;

	ret = __platform_driver_register(&p->pd, owner);
	if (ret) {
		kfree(p);
		return ret;
	}
	mutex_lock(&hi318_lock);
	list_add(&p->node, &hi318_pdrvs);
	mutex_unlock(&hi318_lock);
	return 0;
}
EXPORT_SYMBOL(hi318___platform_driver_register);

void hi318_platform_driver_unregister(struct platform_driver_318 *old)
{
	struct hi318_pdrv *p, *found = NULL;

	mutex_lock(&hi318_lock);
	list_for_each_entry(p, &hi318_pdrvs, node)
		if (p->old == old) {
			found = p;
			list_del(&p->node);
			break;
		}
	mutex_unlock(&hi318_lock);
	if (found) {
		platform_driver_unregister(&found->pd);
		kfree(found);
	}
}
EXPORT_SYMBOL(hi318_platform_driver_unregister);

/* The two OSAL calls: osal_platform.c takes this kernel's layout, which is
 * what the modules built from source pass. */
int hi318_osal_platform_driver_register(struct platform_driver_318 *old)
{
	return hi318___platform_driver_register(old, old->driver.owner ?
						old->driver.owner : THIS_MODULE);
}
EXPORT_SYMBOL(hi318_osal_platform_driver_register);

void hi318_osal_platform_driver_unregister(struct platform_driver_318 *old)
{
	hi318_platform_driver_unregister(old);
}
EXPORT_SYMBOL(hi318_osal_platform_driver_unregister);

/*
 * The ISP maps 64 KiB at each VIU base and writes up to 0x600f8 above it. The
 * SDK's kernel has all device registers mapped at boot and ioremap() returns
 * addresses inside that mapping, so the size never mattered; here the write
 * faults. Map the whole VIU block, 0x70000 as the device tree has it.
 */
#define VIU0_BASE	0x11380000
#define VIU1_BASE	0x11480000
#define VIU_SIZE	0x70000

void *hi318_osal_ioremap(unsigned long phys, int size)
{
	if ((phys == VIU0_BASE || phys == VIU1_BASE) && size < VIU_SIZE)
		size = VIU_SIZE;
	return (void __force *)ioremap(phys, size);
}
EXPORT_SYMBOL(hi318_osal_ioremap);

/*
 * sys and viu map their registers with devm_ioremap_resource() and still call
 * iounmap() on them when they unload, so the driver core unmaps them a second
 * time and warns. Remember who owns a managed mapping and release it as such.
 */
struct hi318_map {
	struct list_head node;
	struct device *dev;
	void __iomem *addr;
};

static LIST_HEAD(hi318_maps);

static void hi318_map_forget(void *data)
{
	struct hi318_map *m = data;

	mutex_lock(&hi318_lock);
	list_del(&m->node);
	mutex_unlock(&hi318_lock);
	kfree(m);
}

void __iomem *hi318_devm_ioremap_resource(struct device *dev,
					  const struct resource *res)
{
	struct hi318_map *m = kzalloc(sizeof(*m), GFP_KERNEL);
	int ret;

	if (!m)
		return IOMEM_ERR_PTR(-ENOMEM);
	m->addr = devm_ioremap_resource(dev, res);
	if (IS_ERR(m->addr)) {
		void __iomem *err = m->addr;

		kfree(m);
		return err;
	}
	m->dev = dev;
	mutex_lock(&hi318_lock);
	list_add(&m->node, &hi318_maps);
	mutex_unlock(&hi318_lock);
	ret = devm_add_action_or_reset(dev, hi318_map_forget, m);
	return ret ? IOMEM_ERR_PTR(ret) : m->addr;
}
EXPORT_SYMBOL(hi318_devm_ioremap_resource);

void hi318_osal_iounmap(void *addr)
{
	struct device *dev = NULL;
	struct hi318_map *m;

	if (!addr)
		return;
	/* The record itself belongs to devres, which may free it once the
	 * lock is dropped. */
	mutex_lock(&hi318_lock);
	list_for_each_entry(m, &hi318_maps, node)
		if (m->addr == (void __iomem *)addr) {
			dev = m->dev;
			m->addr = NULL;
			break;
		}
	mutex_unlock(&hi318_lock);
	if (dev)
		devm_iounmap(dev, (void __iomem *)addr);
	else
		iounmap((void __iomem *)addr);
}
EXPORT_SYMBOL(hi318_osal_iounmap);

#endif /* >= 5.0 */
