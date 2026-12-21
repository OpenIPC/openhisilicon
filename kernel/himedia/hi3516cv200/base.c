#include <linux/version.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/major.h>
#include <linux/stat.h>
#include <linux/init.h>
#include <linux/kmod.h>


#include "base.h"

/*****************************************************************************/
/**** himedia bus  ****/
/*****************************************************************************/

static void himedia_bus_release(struct device *dev)
{
	//printk("himedia bus release\n");
	return;
}

struct device himedia_bus = {
	.init_name	= "himedia",
	.release    = himedia_bus_release
};

/*sysfs modalias store/show*/
static ssize_t modalias_show(struct device *dev, struct device_attribute *a,
							char *buf)
{
	struct himedia_device *pdev = to_himedia_device(dev);
	int len = snprintf(buf, PAGE_SIZE, "himedia:%s\n", pdev->devfs_name);

	return (len >= PAGE_SIZE) ? (PAGE_SIZE - 1) : len;
}


/* 3.12+ deprecated dev_attrs in favour of dev_groups; the field itself
 * was removed in a later version (commit 5f0163a559bb). Mirror the
 * dev_groups pattern. */
static DEVICE_ATTR_RO(modalias);
static struct attribute *himedia_dev_attrs[] = {
	&dev_attr_modalias.attr,
	NULL,
};
ATTRIBUTE_GROUPS(himedia_dev);


/*bus match & uevent*/
/* 6.x added const to the device_driver / device args of bus_type
 * callbacks. Use the modern signature — older kernels accept this
 * silently because the const is added. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
static int himedia_match(struct device *dev, const struct device_driver *drv)
#else
static int himedia_match(struct device *dev, struct device_driver *drv)
#endif
{
	struct himedia_device *pdev = to_himedia_device(dev);
	return (strncmp(pdev->devfs_name, drv->name, sizeof(pdev->devfs_name)) == 0);
}


#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
static int himedia_uevent(const struct device *dev, struct kobj_uevent_env *env)
#else
static int himedia_uevent(struct device *dev, struct kobj_uevent_env *env)
#endif
{
	struct himedia_device	*pdev = to_himedia_device(dev);
	add_uevent_var(env, "MODALIAS=himedia:%s", pdev->devfs_name);
	return 0;
}

/*****************************************************************************/
//pm methods
static int himedia_pm_prepare(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_prepare)
    {
        return 0;
    }
    
    return pdrv->ops->pm_prepare(pdev);
}


static void himedia_pm_complete(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    if (!pdrv->ops || !pdrv->ops->pm_complete)
    {
        return ;
    }
    
    pdrv->ops->pm_complete(pdev);
}

static int himedia_pm_suspend(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);

    //printk(KERN_INFO "%s %d\n", __func__, __LINE__);
    
    if (!pdrv->ops || !pdrv->ops->pm_suspend)
    {
        return 0;
    }
    
    return pdrv->ops->pm_suspend(pdev);
}


static int himedia_pm_resume(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__);
    
    if (!pdrv->ops || !pdrv->ops->pm_resume)
    {
        return 0;
    }
    
    return pdrv->ops->pm_resume(pdev);
}


static int himedia_pm_freeze(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_freeze)
    {
        return 0;
    }
    
    return pdrv->ops->pm_freeze(pdev);
}


static int himedia_pm_thaw(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_thaw)
    {
        return 0;
    }
    
    return pdrv->ops->pm_thaw(pdev);
}


static int himedia_pm_poweroff(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_poweroff)
    {
        return 0;
    }
    
    return pdrv->ops->pm_poweroff(pdev);
}


static int himedia_pm_restore(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_restore)
    {
        return 0;
    }
    
    return pdrv->ops->pm_restore(pdev);
}
static int himedia_pm_suspend_noirq(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__);
    
    if (!pdrv->ops || !pdrv->ops->pm_suspend_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_suspend_noirq(pdev);
}

static int himedia_pm_resume_noirq(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_resume_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_resume_noirq(pdev);
}


static int himedia_pm_freeze_noirq(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_freeze_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_freeze_noirq(pdev);
}

static int himedia_pm_thaw_noirq(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_thaw_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_thaw_noirq(pdev);
}


static int himedia_pm_poweroff_noirq(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_poweroff_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_poweroff_noirq(pdev);
}


static int himedia_pm_restore_noirq(struct device *dev)
{
    struct himedia_device *pdev = to_himedia_device(dev);
    struct himedia_driver *pdrv = to_himedia_driver(dev->driver);
    
    //printk(KERN_INFO "%s %d\n", __func__, __LINE__); 
    
    if (!pdrv->ops || !pdrv->ops->pm_restore_noirq)
    {
        return 0;
    }
    
    return pdrv->ops->pm_restore_noirq(pdev);
}


static struct dev_pm_ops himedia_bus_pm_ops = {
	.prepare        = himedia_pm_prepare,
	.complete       = himedia_pm_complete,
	
	//with irq
	.suspend        = himedia_pm_suspend,
	.resume         = himedia_pm_resume,
	
	.freeze         = himedia_pm_freeze,
	.thaw           = himedia_pm_thaw,
	.poweroff       = himedia_pm_poweroff,
	.restore        = himedia_pm_restore,
	
	//with noirq
	.suspend_noirq  = himedia_pm_suspend_noirq,
	.resume_noirq   = himedia_pm_resume_noirq,
	.freeze_noirq   = himedia_pm_freeze_noirq,
	.thaw_noirq     = himedia_pm_thaw_noirq,
	.poweroff_noirq = himedia_pm_poweroff_noirq,
	.restore_noirq  = himedia_pm_restore_noirq,
};


struct bus_type himedia_bus_type = {
	.name		= "himedia",
	.dev_groups	= himedia_dev_groups,
	.match		= himedia_match,
	.uevent		= himedia_uevent,
	.pm		    = &himedia_bus_pm_ops,
};


int himedia_bus_init(void)
{
	int ret;
	ret = device_register(&himedia_bus);
	if (ret)
		return ret;

	ret = bus_register(&himedia_bus_type);
	if (ret) 
		goto error;

	return 0;
error:
	
	device_unregister(&himedia_bus);
	return ret;
}


void himedia_bus_exit(void)
{
	bus_unregister(&himedia_bus_type);
	device_unregister(&himedia_bus);
}

static void himedia_device_release(struct device *dev)
{
#ifdef HIMEDIA_ABI49
	kfree(container_of(dev, struct himedia_shadow, device));
#endif
}


int himedia_device_register(struct himedia_device *pdev)
{
	struct device *dev;
	int ret;

#ifdef HIMEDIA_ABI49
	struct himedia_shadow *shadow = kzalloc(sizeof(*shadow), GFP_KERNEL);

	if (!shadow)
		return -ENOMEM;
	shadow->himedia = pdev;
	pdev->dev49.shadow = shadow;
#endif
	dev = himedia_dev(pdev);
	dev_set_name(dev, "%s", pdev->devfs_name);
	dev->devt    = MKDEV(HIMEDIA_DEVICE_MAJOR, pdev->minor);
	dev->release = himedia_device_release;
	dev->bus     = &himedia_bus_type;

	ret = device_register(dev);
#ifdef HIMEDIA_ABI49
	if (ret)
		put_device(dev);	/* frees the shadow through ->release */
#endif
	return ret;
}


void himedia_device_unregister(struct himedia_device *pdev)
{
	device_unregister(himedia_dev(pdev));
}


struct himedia_driver *himedia_driver_register(const char *name,
        struct module *owner,  struct himedia_ops *ops)
{
	int ret;
	struct himedia_driver *pdrv;
    
	if( (name == NULL)||(owner == NULL) /*||(ops == NULL)*/)
		return ERR_PTR(-EINVAL);

	pdrv = kzalloc(sizeof(struct himedia_driver) + strlen(name), GFP_KERNEL);
	if (!pdrv) 
        return ERR_PTR(-ENOMEM);
	
	/*init driver object*/
	strncpy(pdrv->name, name, strlen(name));
	
	pdrv->ops  = ops;

	pdrv->driver.name  = pdrv->name;
	pdrv->driver.owner = owner;
	pdrv->driver.bus   = &himedia_bus_type;

	ret = driver_register(&pdrv->driver);
	if(ret){
		kfree(pdrv);
		return ERR_PTR(ret);
	}

	return pdrv;
}

void himedia_driver_unregister(struct himedia_driver *pdrv)
{
    if (pdrv) {
	    driver_unregister(&pdrv->driver);
	    kfree(pdrv);
	}
}

//end!
/*****************************************************************************/

