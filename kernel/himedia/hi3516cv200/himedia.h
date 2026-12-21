#ifndef _LINUX_HIMEDIA_DEVICE_H_
#define _LINUX_HIMEDIA_DEVICE_H_

#include <linux/module.h>
#include <linux/major.h>
#include <linux/device.h>
#include <linux/platform_device.h>

#define HIMEDIA_DEVICE_MAJOR  218
#define HIMEDIA_DYNAMIC_MINOR 255

/*
 * On kernels other than the SDK's 4.9 the blobs still use 4.9's
 * struct himedia_device layout and 4.9 file_operations; see
 * osal_v2_shim/abi49.c. Never on the _lite (4.9) build.
 */
#include <linux/version.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
#define HIMEDIA_ABI49 1
#endif

struct himedia_device;

struct himedia_ops {
    //pm methos
    int (*pm_prepare)(struct himedia_device *);
    void (*pm_complete)(struct himedia_device *);

    int (*pm_suspend)(struct himedia_device *);
    int (*pm_resume)(struct himedia_device *);

    int (*pm_freeze)(struct himedia_device *);
    int (*pm_thaw)(struct himedia_device *);
    int (*pm_poweroff)(struct himedia_device *);
    int (*pm_restore)(struct himedia_device *);

    int (*pm_suspend_late)(struct himedia_device *);
    int (*pm_resume_early)(struct himedia_device *);
    int (*pm_freeze_late)(struct himedia_device *);
    int (*pm_thaw_early)(struct himedia_device *);
    int (*pm_poweroff_late)(struct himedia_device *);
    int (*pm_restore_early)(struct himedia_device *);

    int (*pm_suspend_noirq)(struct himedia_device *);
    int (*pm_resume_noirq)(struct himedia_device *);

    int (*pm_freeze_noirq)(struct himedia_device *);
    int (*pm_thaw_noirq)(struct himedia_device *);
    int (*pm_poweroff_noirq)(struct himedia_device *);
    int (*pm_restore_noirq)(struct himedia_device *);
};

struct himedia_driver{
    struct device_driver driver;
    struct himedia_ops *ops;
	char name[1];
};

#define to_himedia_driver(drv)	\
    container_of((drv), struct himedia_driver, driver)

struct himedia_device  {
	struct list_head list;

#define MAX_LEN 32
    char devfs_name[MAX_LEN];

	unsigned int minor;

#ifdef HIMEDIA_ABI49
    /*
     * The cv200 blobs were built against 4.9, where struct device is 344
     * bytes and 8-aligned, so they find owner/fops/drvops at +392/+396/+400.
     * The real (larger) device lives in struct himedia_shadow; this area
     * keeps the 4.9 layout and holds the pointer to it.
     */
    union {
        u64 abi49[344 / 8];
        struct himedia_shadow *shadow;
    } dev49;
#else
    struct device device;
#endif

	struct module *owner;

	const struct file_operations *fops;

	struct himedia_ops *drvops;

    /*for internal use*/
	struct himedia_driver *driver;
};


#ifdef HIMEDIA_ABI49
struct himedia_shadow {
	struct device device;
	struct himedia_device *himedia;
};
#define himedia_dev(pdev) (&(pdev)->dev49.shadow->device)
#define to_himedia_device(dev) \
    (container_of((dev), struct himedia_shadow, device)->himedia)
#else
#define himedia_dev(pdev) (&(pdev)->device)
#define to_himedia_device(dev) \
    container_of((dev), struct himedia_device, device)
#endif

int himedia_register(struct himedia_device *pdev);

int himedia_unregister(struct himedia_device *pdev);

#define MODULE_ALIAS_HIMEDIA(minor) \
	MODULE_ALIAS("himedia-char-major-" __stringify(HIMEDIA_DEVICE_MAJOR) \
	"-" __stringify(minor))

unsigned long long hi_sched_clock(void);
int himedia_platform_driver_register(void *drv);
void himedia_platform_driver_unregister(void *drv);
void* himedia_platform_get_resource_byname(void *dev, unsigned int type,
    const char *name);
void* himedia_platform_get_resource(void *dev, unsigned int type,
    unsigned int num);
int himedia_platform_get_irq(void *dev, unsigned int num);
int himedia_platform_get_irq_byname(void *dev, const char *name);

#define himedia_module_driver(himedia_driver, himedia_drv_register, himedia_drv_unregister, ...) \
static int __init himedia_driver##_init(void) \
{ \
        return himedia_drv_register(&(himedia_driver)); \
} \
module_init(himedia_driver##_init); \
static void __exit himedia_driver##_exit(void) \
{ \
        himedia_drv_unregister(&(himedia_driver)); \
} \
module_exit(himedia_driver##_exit);

#define himedia_module_platform_driver(platform_driver) \
        himedia_module_driver(platform_driver, himedia_platform_driver_register, \
                        himedia_platform_driver_unregister)

#endif /*_LINUX_HIMEDIA_DEVICE_H_*/
