// SPDX-License-Identifier: GPL-2.0
/*
 * abi49.c -- run the hi3516cv200 vendor blobs, built against Linux 4.9.37,
 * on a newer kernel by translating the kernel structures they share with it.
 *
 * The blobs (kernel/obj/hi3516cv200/) are finished 4.9 modules. Resolving
 * their symbols is not enough: wherever a blob and the kernel both touch the
 * same structure, they disagree on its layout. Measured with offsetof()
 * against the SDK's 4.9.37 tree and the 7.0 neo tree (ARMv5, both UP):
 *
 *                          4.9               7.0
 *   struct device          344 bytes         440 bytes
 *   file_operations        open @48 ...      every slot from llseek on
 *                                            4 bytes later (fop_flags)
 *   struct file            private_data @120 private_data @12, f_flags
 *                          f_flags @28       @20 ...
 *   vm_area_struct         vm_pgoff @76      vm_pgoff @36 ...
 *   platform_driver        id_table @84      id_table @100, driver.pm moves
 *   timer_list             data @16, flags   no data; flags @16
 *                          @20
 *   tasklet_struct         func @12          func @16 (use_callback added)
 *   INIT_WORK's data       0xffffffe0        0xffe00000 (WORK_STRUCT_NO_POOL)
 *
 * Unchanged, so passed straight through: semaphore, wait_queue_head/entry,
 * work_struct, miscdevice, resource, of_device_id, platform_device.dev,
 * poll_table, kernel_param.
 *
 * What this file does about the rest:
 *
 *   - File operations. himedia and misc devices are never handed a
 *     blob's 4.9 file_operations; hi49_fops() returns a modern one
 *     whose handlers build a 4.9 struct file and inode per open file
 *     (struct hi49_file) and call the blob's handlers with those. The blob's
 *     file->private_data lives in that copy, where it expects it. poll gets
 *     a poll_table whose _qproc swaps the real file back in before the
 *     kernel's __pollwait sees it; mmap gets a 4.9 vm_area_struct, and the
 *     blob's remap_pfn_range() on it is redirected to the real one.
 *
 *   - Kernel calls that take one of those structures. The blobs are relinked
 *     (blob_relink.kbuild, BLOB_REDEFINE_SYMS) so they call hi49_<symbol>
 *     instead of the kernel's <symbol>: remap_pfn_range, misc_register,
 *     misc_deregister, init_timer_key, add_timer, del_timer,
 *     __tasklet_schedule, queue_work_on, proc_create_data,
 *     himedia_register/unregister,
 *     himedia_platform_driver_register/unregister,
 *     request_threaded_irq/free_irq (to run handlers with a 4.9
 *     thread_info, see hi49_ti_enter()), and the raw
 *     user-access entry points arm_copy_{from,to}_user and __get_user_1
 *     (the SDK kernel had software PAN off, so the blobs never open user
 *     access). Timers and
 *     tasklets get a modern twin per 4.9 object, whose callback calls the
 *     blob's function with the blob's data.
 *
 *   - himedia: the blobs' himedia_register()/himedia_platform_driver_register()
 *     calls are redirected too, and given native structures; himedia itself
 *     stays native for the source modules that use it (isp, mipi_rx).
 *
 * None of this is built for the 4.9 kernel itself (the _lite boards).
 */
#include <linux/module.h>
#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)

#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/miscdevice.h>
#include <linux/platform_device.h>
#include <linux/timer.h>
#include <linux/interrupt.h>
#include <linux/workqueue.h>
#include <linux/proc_fs.h>
#include <linux/sysctl.h>
#include <linux/uaccess.h>
#include <linux/mm_types.h>
#include "abi49.h"
#include "himedia.h"

/* ---- 4.9.37 layouts (hi3516cv200 SDK kernel, ARMv5, !SMP) ------------- */

#define FOPS49_OWNER		0
#define FOPS49_LLSEEK		4
#define FOPS49_READ		8
#define FOPS49_WRITE		12
#define FOPS49_POLL		32
#define FOPS49_UNLOCKED_IOCTL	36
#define FOPS49_MMAP		44
#define FOPS49_OPEN		48
#define FOPS49_RELEASE		56

#define FILE49_SIZE		144
#define FILE49_F_INODE		16
#define FILE49_F_OP		20
#define FILE49_F_COUNT		24
#define FILE49_F_FLAGS		28
#define FILE49_F_MODE		32
#define FILE49_F_POS		48
#define FILE49_PRIVATE_DATA	120

#define INODE49_SIZE		296
#define INODE49_I_RDEV		44
#define INODE49_I_PRIVATE	288

#define VMA49_SIZE		88
#define VMA49_VM_START		0
#define VMA49_VM_END		4
#define VMA49_VM_MM		32
#define VMA49_VM_PAGE_PROT	36
#define VMA49_VM_FLAGS		40
#define VMA49_VM_OPS		72
#define VMA49_VM_PGOFF		76
#define VMA49_VM_FILE		80
#define VMA49_VM_PRIVATE_DATA	84

#define MISC49_MINOR		0
#define MISC49_NAME		4
#define MISC49_FOPS		8
#define MISC49_THIS_DEVICE	24
#define MISC49_NODENAME		32
#define MISC49_MODE		36

#define PDRV49_PROBE		0
#define PDRV49_REMOVE		4
#define PDRV49_SHUTDOWN		8
#define PDRV49_SUSPEND		12
#define PDRV49_RESUME		16
#define PDRV49_DRIVER		20	/* struct device_driver, 64 bytes */
#define DRV49_NAME		0
#define DRV49_OWNER		8
#define DRV49_MOD_NAME		12
#define DRV49_SUPPRESS_BIND	16
#define DRV49_PROBE_TYPE	20
#define DRV49_OF_MATCH_TABLE	24
#define DRV49_PM		56
#define PDRV49_ID_TABLE		84

#define TIMER49_PENDING		4	/* entry.pprev: timer_pending() */
#define TIMER49_EXPIRES		8
#define TIMER49_FUNCTION	12
#define TIMER49_DATA		16

#define TASKLET49_STATE		4
#define TASKLET49_FUNC		12
#define TASKLET49_DATA		16

#define WORK49_NO_POOL		0xffffffe0UL	/* 4.9's WORK_STRUCT_NO_POOL */

/* ---- field access --------------------------------------------------- */

#define AT(base, off)		((void *)((char *)(base) + (off)))
#define PTR49(base, off)	(*(void **)AT(base, off))
#define U32_49(base, off)	(*(u32 *)AT(base, off))

typedef int (*open49_t)(void *inode49, void *file49);
typedef long (*ioctl49_t)(void *file49, unsigned int cmd, unsigned long arg);
typedef unsigned int (*poll49_t)(void *file49, poll_table *pt);
typedef int (*mmap49_t)(void *file49, void *vma49);
typedef ssize_t (*read49_t)(void *file49, char __user *buf, size_t n,
			    loff_t *pos);
typedef ssize_t (*write49_t)(void *file49, const char __user *buf, size_t n,
			     loff_t *pos);
typedef loff_t (*llseek49_t)(void *file49, loff_t off, int whence);

/* ---- thread_info ------------------------------------------------------ */

/*
 * 4.9's current_thread_info() is "sp & ~(THREAD_SIZE - 1)", and the blobs
 * inline it: preempt_count (+4) for in_atomic() choices of gfp flags,
 * addr_limit (+8) in every inlined access_ok(), task (+12) for current.
 * 7.0 ARM has THREAD_INFO_IN_TASK, so the bottom of the stack holds only
 * STACK_END_MAGIC (at +0, left alone): the blobs read stack garbage, and
 * in_atomic() reports process context even in IRQ handlers. Every entry
 * into blob code this file controls writes the fields first; 4.9 was
 * PREEMPT_NONE, so 0 on a task stack is what the blobs always saw there.
 *
 * current: the one blob use is sys's SYS_VirtToPhys (a SYS ioctl), which
 * walks current->mm->pgd at 4.9 offsets (task +316, mm +32; 7.0 has them
 * at +1032 and +24). So task points at a fake one, the stack bottom itself:
 * its +316 points to a fake mm at +320 whose pgd (+352) is the real one.
 * ARM's non-LPAE page tables did not change, so the blob's walk is valid.
 * The 4.9 blobs never hand current to the kernel (their wait_event*() go
 * through prepare_to_wait_event()), unlike cv100's; see abi30.c.
 */
#define TI49_PREEMPT		4
#define TI49_ADDR_LIMIT		8
#define TI49_TASK		12
#define TASK49_MM		316
#define FAKE49_MM		320
#define MM49_PGD		32

static void hi49_ti_enter(unsigned int preempt)
{
	unsigned long sp;
	char *bottom;

	asm volatile("mov %0, sp" : "=r"(sp));
	bottom = (char *)(sp & ~(THREAD_SIZE - 1));
	*(u32 *)(bottom + TI49_PREEMPT) = preempt;
	*(u32 *)(bottom + TI49_ADDR_LIMIT) = TASK_SIZE;
	*(void **)(bottom + TI49_TASK) = bottom;	/* the fake task */
	*(void **)(bottom + TASK49_MM) = bottom + FAKE49_MM;
	*(void **)(bottom + FAKE49_MM + MM49_PGD) =
		current->mm ? current->mm->pgd : NULL;
}

#define HI49_ENTER()		hi49_ti_enter(0)
#define HI49_ENTER_IRQ()	hi49_ti_enter(HARDIRQ_OFFSET)
#define HI49_ENTER_BH()		hi49_ti_enter(SOFTIRQ_OFFSET)

/* ---- file operations -------------------------------------------------- */

struct hi49_bridge {
	struct list_head node;
	const void *fops49;
	struct file_operations fops;
};

struct hi49_file {
	u64 file49[FILE49_SIZE / 8];
	u64 inode49[INODE49_SIZE / 8];
	const void *fops49;
};

struct hi49_misc {
	struct list_head node;
	void *misc49;
	struct miscdevice md;
};

static LIST_HEAD(hi49_bridges);
static LIST_HEAD(hi49_miscs);
static DEFINE_MUTEX(hi49_lock);

static inline const void *hi49_fops49_of(struct file *file)
{
	return container_of(file->f_op, struct hi49_bridge, fops)->fops49;
}

static inline void hi49_sync_in(struct hi49_file *hf, struct file *file)
{
	U32_49(hf->file49, FILE49_F_FLAGS) = file->f_flags;
	*(loff_t *)AT(hf->file49, FILE49_F_POS) = file->f_pos;
}

static int hi49_open(struct inode *inode, struct file *file)
{
	const void *fops49 = hi49_fops49_of(file);
	open49_t open49 = PTR49(fops49, FOPS49_OPEN);
	struct hi49_file *hf;
	struct hi49_misc *m;
	void *misc49 = NULL;
	int ret;

	HI49_ENTER();
	/* misc_open() left our struct miscdevice here; 4.9's left the blob's. */
	if (file->private_data) {
		mutex_lock(&hi49_lock);
		list_for_each_entry(m, &hi49_miscs, node)
			if (file->private_data == &m->md)
				misc49 = m->misc49;
		mutex_unlock(&hi49_lock);
	}

	hf = kzalloc(sizeof(*hf), GFP_KERNEL);
	if (!hf)
		return -ENOMEM;
	hf->fops49 = fops49;
	U32_49(hf->inode49, INODE49_I_RDEV) = inode->i_rdev;
	PTR49(hf->inode49, INODE49_I_PRIVATE) = inode->i_private;
	PTR49(hf->file49, FILE49_F_INODE) = hf->inode49;
	PTR49(hf->file49, FILE49_F_OP) = (void *)fops49;
	U32_49(hf->file49, FILE49_F_COUNT) = 1;
	U32_49(hf->file49, FILE49_F_MODE) = (__force u32)file->f_mode;
	PTR49(hf->file49, FILE49_PRIVATE_DATA) = misc49;
	HI49_ENTER();
	hi49_sync_in(hf, file);
	file->private_data = hf;

	if (open49) {
		ret = open49(hf->inode49, hf->file49);
		if (ret) {
			file->private_data = NULL;
			kfree(hf);
			return ret;
		}
	}
	return 0;
}

static int hi49_release(struct inode *inode, struct file *file)
{
	struct hi49_file *hf = file->private_data;
	open49_t release49 = PTR49(hf->fops49, FOPS49_RELEASE);
	int ret = 0;

	HI49_ENTER();
	if (release49)
		ret = release49(hf->inode49, hf->file49);
	kfree(hf);
	return ret;
}

static long hi49_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct hi49_file *hf = file->private_data;
	ioctl49_t ioctl49 = PTR49(hf->fops49, FOPS49_UNLOCKED_IOCTL);

	HI49_ENTER();
	hi49_sync_in(hf, file);
	return ioctl49(hf->file49, cmd, arg);
}

static ssize_t hi49_read(struct file *file, char __user *buf, size_t n,
			 loff_t *pos)
{
	struct hi49_file *hf = file->private_data;
	read49_t read49 = PTR49(hf->fops49, FOPS49_READ);

	HI49_ENTER();
	hi49_sync_in(hf, file);
	return read49(hf->file49, buf, n, pos);
}

static ssize_t hi49_write(struct file *file, const char __user *buf,
			  size_t n, loff_t *pos)
{
	struct hi49_file *hf = file->private_data;
	write49_t write49 = PTR49(hf->fops49, FOPS49_WRITE);

	HI49_ENTER();
	hi49_sync_in(hf, file);
	return write49(hf->file49, buf, n, pos);
}

static loff_t hi49_llseek(struct file *file, loff_t off, int whence)
{
	struct hi49_file *hf = file->private_data;
	llseek49_t llseek49 = PTR49(hf->fops49, FOPS49_LLSEEK);
	loff_t ret;

	HI49_ENTER();
	hi49_sync_in(hf, file);
	ret = llseek49(hf->file49, off, whence);
	if (ret >= 0)
		file->f_pos = *(loff_t *)AT(hf->file49, FILE49_F_POS);
	return ret;
}

/*
 * The blob's inline poll_wait() calls pt->_qproc(file49, wq, pt). The
 * kernel's __pollwait() takes a reference on that file, so it must get the
 * real one.
 */
struct hi49_pt {
	poll_table pt;
	struct file *file;
	poll_table *real;
};

static void hi49_qproc(struct file *file49, wait_queue_head_t *wq,
		       poll_table *p)
{
	struct hi49_pt *h = container_of(p, struct hi49_pt, pt);

	h->real->_qproc(h->file, wq, h->real);
}

static __poll_t hi49_poll(struct file *file, poll_table *pt)
{
	struct hi49_file *hf = file->private_data;
	poll49_t poll49 = PTR49(hf->fops49, FOPS49_POLL);
	struct hi49_pt h;

	HI49_ENTER();
	hi49_sync_in(hf, file);
	if (!pt || !pt->_qproc)
		return (__force __poll_t)poll49(hf->file49, pt);
	h.pt._qproc = hi49_qproc;
	h.pt._key = pt->_key;
	h.file = file;
	h.real = pt;
	return (__force __poll_t)poll49(hf->file49, &h.pt);
}

#define HI49_VMA_MAGIC 0x76616134	/* "vma4" */

struct hi49_vma {
	u64 vma49[VMA49_SIZE / 8];	/* first: the blob gets this address */
	u32 magic;
	struct vm_area_struct *real;
};

static int hi49_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct hi49_file *hf = file->private_data;
	mmap49_t mmap49 = PTR49(hf->fops49, FOPS49_MMAP);
	struct hi49_vma h = { .magic = HI49_VMA_MAGIC, .real = vma };
	int ret;

	U32_49(h.vma49, VMA49_VM_START) = vma->vm_start;
	U32_49(h.vma49, VMA49_VM_END) = vma->vm_end;
	PTR49(h.vma49, VMA49_VM_MM) = vma->vm_mm;
	U32_49(h.vma49, VMA49_VM_PAGE_PROT) = pgprot_val(vma->vm_page_prot);
	U32_49(h.vma49, VMA49_VM_FLAGS) = vma->vm_flags;
	U32_49(h.vma49, VMA49_VM_PGOFF) = vma->vm_pgoff;
	PTR49(h.vma49, VMA49_VM_FILE) = hf->file49;
	PTR49(h.vma49, VMA49_VM_PRIVATE_DATA) = vma->vm_private_data;

	HI49_ENTER();
	hi49_sync_in(hf, file);
	ret = mmap49(hf->file49, h.vma49);
	if (PTR49(h.vma49, VMA49_VM_OPS))
		pr_warn_once("abi49: a blob set vm_ops in mmap; not translated\n");
	h.magic = 0;
	return ret;
}

int hi49_remap_pfn_range(void *vma49, unsigned long addr, unsigned long pfn,
			 unsigned long size, pgprot_t prot)
{
	struct hi49_vma *h = vma49;

	if (WARN_ON_ONCE(h->magic != HI49_VMA_MAGIC))
		return -EINVAL;
	return remap_pfn_range(h->real, addr, pfn, size, prot);
}
EXPORT_SYMBOL(hi49_remap_pfn_range);

static const struct file_operations *hi49_fops(const void *fops49)
{
	struct hi49_bridge *b;

	if (!fops49)
		return NULL;
	mutex_lock(&hi49_lock);
	list_for_each_entry(b, &hi49_bridges, node)
		if (b->fops49 == fops49)
			goto out;
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		goto out;
	b->fops49 = fops49;
	b->fops.owner = PTR49(fops49, FOPS49_OWNER);
	b->fops.open = hi49_open;
	b->fops.release = hi49_release;
	if (PTR49(fops49, FOPS49_UNLOCKED_IOCTL))
		b->fops.unlocked_ioctl = hi49_ioctl;
	if (PTR49(fops49, FOPS49_POLL))
		b->fops.poll = hi49_poll;
	if (PTR49(fops49, FOPS49_MMAP))
		b->fops.mmap = hi49_mmap;
	if (PTR49(fops49, FOPS49_READ))
		b->fops.read = hi49_read;
	if (PTR49(fops49, FOPS49_WRITE))
		b->fops.write = hi49_write;
	if (PTR49(fops49, FOPS49_LLSEEK))
		b->fops.llseek = hi49_llseek;
	list_add(&b->node, &hi49_bridges);
out:
	mutex_unlock(&hi49_lock);
	return b ? &b->fops : NULL;
}

/* ---- misc devices ----------------------------------------------------- */

int hi49_misc_register(void *misc49)
{
	struct hi49_misc *m = kzalloc(sizeof(*m), GFP_KERNEL);
	int ret;

	if (!m)
		return -ENOMEM;
	m->misc49 = misc49;
	m->md.minor = (int)U32_49(misc49, MISC49_MINOR);
	m->md.name = PTR49(misc49, MISC49_NAME);
	m->md.fops = hi49_fops(PTR49(misc49, MISC49_FOPS));
	m->md.nodename = PTR49(misc49, MISC49_NODENAME);
	m->md.mode = *(u16 *)AT(misc49, MISC49_MODE);
	if (!m->md.fops) {
		kfree(m);
		return -ENOMEM;
	}
	ret = misc_register(&m->md);
	if (ret) {
		kfree(m);
		return ret;
	}
	U32_49(misc49, MISC49_MINOR) = m->md.minor;
	PTR49(misc49, MISC49_THIS_DEVICE) = m->md.this_device;
	mutex_lock(&hi49_lock);
	list_add(&m->node, &hi49_miscs);
	mutex_unlock(&hi49_lock);
	return 0;
}
EXPORT_SYMBOL(hi49_misc_register);

void hi49_misc_deregister(void *misc49)
{
	struct hi49_misc *m, *found = NULL;

	mutex_lock(&hi49_lock);
	list_for_each_entry(m, &hi49_miscs, node)
		if (m->misc49 == misc49) {
			found = m;
			list_del(&m->node);
			break;
		}
	mutex_unlock(&hi49_lock);
	if (found) {
		misc_deregister(&found->md);
		kfree(found);
	}
}
EXPORT_SYMBOL(hi49_misc_deregister);

/*
 * Is @owner linked from a vendor blob? HI49_BLOB_MODULES is " name name ",
 * generated by hi3516cv200.kbuild from the modules built out of
 * kernel/obj/hi3516cv200/. Source modules (isp, mipi_rx, ...) use this
 * kernel's own layouts and pass through untouched.
 */
#ifndef HI49_BLOB_MODULES
#error "HI49_BLOB_MODULES must come from the family kbuild"
#endif

static bool hi49_is_blob(const struct module *owner)
{
	const char *list = HI49_BLOB_MODULES, *p;
	size_t n;

	if (!owner)
		return false;
	n = strlen(owner->name);
	for (p = strstr(list, owner->name); p; p = strstr(p + 1, owner->name))
		if (p[-1] == ' ' && p[n] == ' ')
			return true;
	return false;
}

/* ---- himedia devices ---------------------------------------------------- */

/*
 * base's CMPI_RegisterDevice() builds a 4.9 struct himedia_device: 344-byte
 * struct device at +48, so owner/fops/drvops at +392/+396/+400. himedia is
 * built for this kernel and also serves source modules (mipi_rx, ...), so
 * the blob's call is redirected here and given a native copy instead.
 */
#define HIMEDIA49_DEVFS_NAME	8
#define HIMEDIA49_MINOR		40
#define HIMEDIA49_OWNER		392
#define HIMEDIA49_FOPS		396
#define HIMEDIA49_DRVOPS	400

struct hi49_himedia {
	struct list_head node;
	void *himedia49;
	struct himedia_device hd;
};

static LIST_HEAD(hi49_himedias);

int hi49_himedia_register(void *himedia49)
{
	struct hi49_himedia *h = kzalloc(sizeof(*h), GFP_KERNEL);
	const void *fops;
	int ret;

	if (!h)
		return -ENOMEM;
	h->himedia49 = himedia49;
	INIT_LIST_HEAD(&h->hd.list);
	strscpy(h->hd.devfs_name, AT(himedia49, HIMEDIA49_DEVFS_NAME),
		sizeof(h->hd.devfs_name));
	h->hd.minor = U32_49(himedia49, HIMEDIA49_MINOR);
	h->hd.owner = PTR49(himedia49, HIMEDIA49_OWNER);
	/*
	 * base also registers source modules' devices (open_isp's), whose
	 * file_operations are already native. owner is at +0 in both layouts.
	 */
	fops = PTR49(himedia49, HIMEDIA49_FOPS);
	h->hd.fops = fops && hi49_is_blob(PTR49(fops, FOPS49_OWNER)) ?
		     hi49_fops(fops) : fops;
	/*
	 * A blob's himedia_ops callbacks expect its 4.9 struct himedia_device,
	 * so blob devices get no PM ops (cameras do not suspend); a source
	 * module's take the native one himedia hands them.
	 */
	h->hd.drvops = fops && !hi49_is_blob(PTR49(fops, FOPS49_OWNER)) ?
		       PTR49(himedia49, HIMEDIA49_DRVOPS) : NULL;
	if (!h->hd.fops) {
		kfree(h);
		return -ENOMEM;
	}
	ret = himedia_register(&h->hd);
	if (ret) {
		kfree(h);
		return ret;
	}
	U32_49(himedia49, HIMEDIA49_MINOR) = h->hd.minor;	/* dynamic minor */
	mutex_lock(&hi49_lock);
	list_add(&h->node, &hi49_himedias);
	mutex_unlock(&hi49_lock);
	return 0;
}
EXPORT_SYMBOL(hi49_himedia_register);

int hi49_himedia_unregister(void *himedia49)
{
	struct hi49_himedia *h, *found = NULL;
	int ret = -EINVAL;

	mutex_lock(&hi49_lock);
	list_for_each_entry(h, &hi49_himedias, node)
		if (h->himedia49 == himedia49) {
			found = h;
			list_del(&h->node);
			break;
		}
	mutex_unlock(&hi49_lock);
	if (found) {
		ret = himedia_unregister(&found->hd);
		kfree(found);
	}
	return ret;
}
EXPORT_SYMBOL(hi49_himedia_unregister);

/* ---- platform drivers ------------------------------------------------- */

struct hi49_pdrv {
	struct list_head node;
	void *drv49;
	struct platform_driver pd;
};

static LIST_HEAD(hi49_pdrvs);

int hi49_himedia_platform_driver_register(void *drv49)
{
	struct module *owner;
	struct hi49_pdrv *p = kzalloc(sizeof(*p), GFP_KERNEL);
	void *d = AT(drv49, PDRV49_DRIVER);
	int ret;

	if (!p)
		return -ENOMEM;
	p->drv49 = drv49;
	p->pd.probe = PTR49(drv49, PDRV49_PROBE);
	/* 4.9's remove returns int; nothing reads it on ARM's AAPCS. */
	p->pd.remove = PTR49(drv49, PDRV49_REMOVE);
	p->pd.shutdown = PTR49(drv49, PDRV49_SHUTDOWN);
	p->pd.suspend = PTR49(drv49, PDRV49_SUSPEND);
	p->pd.resume = PTR49(drv49, PDRV49_RESUME);
	p->pd.id_table = PTR49(drv49, PDRV49_ID_TABLE);
	p->pd.driver.name = PTR49(d, DRV49_NAME);
	p->pd.driver.mod_name = PTR49(d, DRV49_MOD_NAME);
	p->pd.driver.suppress_bind_attrs = *(bool *)AT(d, DRV49_SUPPRESS_BIND);
	p->pd.driver.probe_type = U32_49(d, DRV49_PROBE_TYPE);
	p->pd.driver.of_match_table = PTR49(d, DRV49_OF_MATCH_TABLE);
	p->pd.driver.pm = PTR49(d, DRV49_PM);

	/* the blob's THIS_MODULE: its relinked module's real struct module */
	owner = PTR49(d, DRV49_OWNER) ? PTR49(d, DRV49_OWNER) : THIS_MODULE;
	ret = __platform_driver_register(&p->pd, owner);
	if (ret) {
		kfree(p);
		return ret;
	}
	mutex_lock(&hi49_lock);
	list_add(&p->node, &hi49_pdrvs);
	mutex_unlock(&hi49_lock);
	return 0;
}
EXPORT_SYMBOL(hi49_himedia_platform_driver_register);

void hi49_himedia_platform_driver_unregister(void *drv49)
{
	struct hi49_pdrv *p, *found = NULL;

	mutex_lock(&hi49_lock);
	list_for_each_entry(p, &hi49_pdrvs, node)
		if (p->drv49 == drv49) {
			found = p;
			list_del(&p->node);
			break;
		}
	mutex_unlock(&hi49_lock);
	if (found) {
		platform_driver_unregister(&found->pd);
		kfree(found);
	}
}
EXPORT_SYMBOL(hi49_himedia_platform_driver_unregister);

/* ---- proc ------------------------------------------------------------- */

struct hi49_proc {
	struct list_head node;
	const void *fops49;
	struct proc_ops ops;
};

static LIST_HEAD(hi49_procs);

/*
 * The blobs' proc handlers are seq_file ones (single_open, seq_read,
 * seq_lseek, single_release); they work on the real file, so only the
 * table needs translating.
 */
struct proc_dir_entry *hi49_proc_create_data(const char *name, umode_t mode,
					     struct proc_dir_entry *parent,
					     const void *fops49, void *data)
{
	struct hi49_proc *p;

	mutex_lock(&hi49_lock);
	list_for_each_entry(p, &hi49_procs, node)
		if (p->fops49 == fops49)
			goto found;
	p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p) {
		mutex_unlock(&hi49_lock);
		return NULL;
	}
	p->fops49 = fops49;
	p->ops.proc_open = PTR49(fops49, FOPS49_OPEN);
	p->ops.proc_read = PTR49(fops49, FOPS49_READ);
	p->ops.proc_write = PTR49(fops49, FOPS49_WRITE);
	p->ops.proc_lseek = PTR49(fops49, FOPS49_LLSEEK);
	p->ops.proc_release = PTR49(fops49, FOPS49_RELEASE);
	list_add(&p->node, &hi49_procs);
found:
	mutex_unlock(&hi49_lock);
	return proc_create_data(name, mode, parent, &p->ops, data);
}
EXPORT_SYMBOL(hi49_proc_create_data);

/* ---- timers ----------------------------------------------------------- */

/*
 * A blob's 4.9 timer_list is 24 bytes with .data at +16, where 7.0 keeps
 * .flags. The kernel only ever sees a modern twin; the blob's copy keeps
 * expires/function/data, and entry.pprev as its timer_pending() flag.
 */
struct hi49_timer {
	struct list_head node;
	void *timer49;
	struct timer_list t;
};

static LIST_HEAD(hi49_timers);
static DEFINE_SPINLOCK(hi49_timer_lock);

static void hi49_timer_fn(struct timer_list *t)
{
	struct hi49_timer *h = container_of(t, struct hi49_timer, t);
	void (*fn)(unsigned long) = PTR49(h->timer49, TIMER49_FUNCTION);

	PTR49(h->timer49, TIMER49_PENDING) = NULL;
	HI49_ENTER_BH();
	fn(U32_49(h->timer49, TIMER49_DATA));
}

static struct hi49_timer *hi49_timer_get(void *timer49)
{
	struct hi49_timer *h;
	unsigned long flags;

	spin_lock_irqsave(&hi49_timer_lock, flags);
	list_for_each_entry(h, &hi49_timers, node)
		if (h->timer49 == timer49)
			goto out;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (h) {
		h->timer49 = timer49;
		timer_setup(&h->t, hi49_timer_fn, 0);
		list_add(&h->node, &hi49_timers);
	}
out:
	spin_unlock_irqrestore(&hi49_timer_lock, flags);
	return h;
}

void hi49_init_timer_key(void *timer49, unsigned int flags, const char *name,
			 void *key)
{
	memset(timer49, 0, TIMER49_EXPIRES);	/* entry: not pending */
	hi49_timer_get(timer49);
}
EXPORT_SYMBOL(hi49_init_timer_key);

void hi49_add_timer(void *timer49)
{
	struct hi49_timer *h = hi49_timer_get(timer49);

	if (WARN_ON_ONCE(!h))
		return;
	PTR49(timer49, TIMER49_PENDING) = (void *)1;
	/* mod_timer: 4.9 blobs re-arm timers that may still be pending */
	mod_timer(&h->t, U32_49(timer49, TIMER49_EXPIRES));
}
EXPORT_SYMBOL(hi49_add_timer);

int hi49_del_timer(void *timer49)
{
	struct hi49_timer *h = hi49_timer_get(timer49);

	PTR49(timer49, TIMER49_PENDING) = NULL;
	return h ? timer_delete(&h->t) : 0;
}
EXPORT_SYMBOL(hi49_del_timer);

/* ---- tasklets --------------------------------------------------------- */

struct hi49_tasklet {
	struct list_head node;
	void *tasklet49;
	struct tasklet_struct t;
};

static LIST_HEAD(hi49_tasklets);

static void hi49_tasklet_fn(unsigned long arg)
{
	struct hi49_tasklet *h = (void *)arg;
	void (*fn)(unsigned long) = PTR49(h->tasklet49, TASKLET49_FUNC);

	/* the blob's inline tasklet_schedule() set this on its own copy */
	clear_bit(TASKLET_STATE_SCHED, AT(h->tasklet49, TASKLET49_STATE));
	HI49_ENTER_BH();
	fn(U32_49(h->tasklet49, TASKLET49_DATA));
}

void hi49___tasklet_schedule(void *tasklet49)
{
	struct hi49_tasklet *h;
	unsigned long flags;

	spin_lock_irqsave(&hi49_timer_lock, flags);
	list_for_each_entry(h, &hi49_tasklets, node)
		if (h->tasklet49 == tasklet49)
			goto found;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (!h) {
		spin_unlock_irqrestore(&hi49_timer_lock, flags);
		WARN_ON_ONCE(1);
		return;
	}
	h->tasklet49 = tasklet49;
	tasklet_init(&h->t, hi49_tasklet_fn, (unsigned long)h);
	list_add(&h->node, &hi49_tasklets);
found:
	spin_unlock_irqrestore(&hi49_timer_lock, flags);
	tasklet_schedule(&h->t);
}
EXPORT_SYMBOL(hi49___tasklet_schedule);

/* ---- sysctl ----------------------------------------------------------- */

/* 4.9 struct ctl_table: 36 bytes, with .child; 7.0's is 32, without. */
#define CTL49_SIZE		36
#define CTL49_PROCNAME		0
#define CTL49_DATA		4
#define CTL49_MAXLEN		8
#define CTL49_MODE		12
#define CTL49_CHILD		16
#define CTL49_PROC_HANDLER	20
#define CTL49_POLL		24
#define CTL49_EXTRA1		28
#define CTL49_EXTRA2		32

/*
 * Register a blob's 4.9 ctl_table tree under @path: one modern table per
 * directory that has leaves. Returns the first header registered, which is
 * what the blob later hands to unregister_sysctl_table(); a tree with leaves
 * in several directories keeps the others registered for good. The tables
 * are never freed -- the kernel keeps pointing at them.
 */
struct ctl_table_header *hi49_register_sysctl(const char *path,
					      const void *table49)
{
	struct ctl_table_header *first = NULL, *h;
	struct ctl_table *t;
	const char *e;
	int n = 0, i, j;

	for (e = table49; PTR49(e, CTL49_PROCNAME); e += CTL49_SIZE)
		if (!PTR49(e, CTL49_CHILD))
			n++;
	if (n) {
		t = kcalloc(n + 1, sizeof(*t), GFP_KERNEL);
		if (!t)
			return NULL;
		for (e = table49, j = 0; PTR49(e, CTL49_PROCNAME); e += CTL49_SIZE) {
			if (PTR49(e, CTL49_CHILD))
				continue;
			t[j].procname = PTR49(e, CTL49_PROCNAME);
			t[j].data = PTR49(e, CTL49_DATA);
			t[j].maxlen = (int)U32_49(e, CTL49_MAXLEN);
			t[j].mode = *(u16 *)AT(e, CTL49_MODE);
			t[j].proc_handler = PTR49(e, CTL49_PROC_HANDLER);
			t[j].poll = PTR49(e, CTL49_POLL);
			t[j].extra1 = PTR49(e, CTL49_EXTRA1);
			t[j].extra2 = PTR49(e, CTL49_EXTRA2);
			j++;
		}
		first = register_sysctl_sz(path, t, n);
		if (!first)
			kfree(t);
	}
	for (e = table49, i = 0; PTR49(e, CTL49_PROCNAME); e += CTL49_SIZE, i++) {
		char *sub;

		if (!PTR49(e, CTL49_CHILD))
			continue;
		sub = *path ? kasprintf(GFP_KERNEL, "%s/%s", path,
					(char *)PTR49(e, CTL49_PROCNAME))
			    : kstrdup(PTR49(e, CTL49_PROCNAME), GFP_KERNEL);
		if (!sub)
			continue;
		h = hi49_register_sysctl(sub, PTR49(e, CTL49_CHILD));
		kfree(sub);	/* register_sysctl copies the path */
		if (!first)
			first = h;
	}
	return first;
}

/* ---- user access -------------------------------------------------------- */

/*
 * The SDK's 4.9 kernel had CONFIG_CPU_SW_DOMAIN_PAN off, so the blobs'
 * inlined copy_{from,to}_user() call arm_copy_* without opening user access
 * first; on a PAN kernel that is a domain fault. (__get_user_1 is in
 * abi49_uaccess.S: it has a register calling convention.)
 */
unsigned long hi49_arm_copy_from_user(void *to, const void __user *from,
				      unsigned long n)
{
	unsigned int ua = uaccess_save_and_enable();

	n = arm_copy_from_user(to, from, n);
	uaccess_restore(ua);
	return n;
}
EXPORT_SYMBOL(hi49_arm_copy_from_user);

unsigned long hi49_arm_copy_to_user(void __user *to, const void *from,
				    unsigned long n)
{
	unsigned int ua = uaccess_save_and_enable();

	n = arm_copy_to_user(to, from, n);
	uaccess_restore(ua);
	return n;
}
EXPORT_SYMBOL(hi49_arm_copy_to_user);

/* ---- allocation flags ------------------------------------------------- */

/*
 * Every __GFP_* bit moved between 4.9 and 7.0 (4.9's GFP_KERNEL is
 * 0x24000c0). The blobs pass 4.9 values to __kmalloc()/kmem_cache_alloc(),
 * which cv200_shim.c re-exports; those translate through here. 4.9 bits
 * with no 7.0 meaning (COLD, NOTRACK, OTHER_NODE, ATOMIC -- 7.0 spells
 * GFP_ATOMIC as HIGH|KSWAPD_RECLAIM) are dropped.
 */
static const struct { u32 bit49; gfp_t gfp; } hi49_gfp_map[] = {
	{ 0x1,       __GFP_DMA },
	{ 0x2,       __GFP_HIGHMEM },
	{ 0x4,       __GFP_DMA32 },
	{ 0x8,       __GFP_MOVABLE },
	{ 0x10,      __GFP_RECLAIMABLE },
	{ 0x20,      __GFP_HIGH },
	{ 0x40,      __GFP_IO },
	{ 0x80,      __GFP_FS },
	{ 0x200,     __GFP_NOWARN },
	{ 0x400,     __GFP_RETRY_MAYFAIL },	/* 4.9 __GFP_REPEAT */
	{ 0x800,     __GFP_NOFAIL },
	{ 0x1000,    __GFP_NORETRY },
	{ 0x2000,    __GFP_MEMALLOC },
	{ 0x4000,    __GFP_COMP },
	{ 0x8000,    __GFP_ZERO },
	{ 0x10000,   __GFP_NOMEMALLOC },
	{ 0x20000,   __GFP_HARDWALL },
	{ 0x40000,   __GFP_THISNODE },
	{ 0x100000,  __GFP_ACCOUNT },
	{ 0x400000,  __GFP_DIRECT_RECLAIM },
	{ 0x1000000, __GFP_WRITE },
	{ 0x2000000, __GFP_KSWAPD_RECLAIM },
};

gfp_t hi49_gfp(u32 flags49)
{
	gfp_t gfp = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(hi49_gfp_map); i++)
		if (flags49 & hi49_gfp_map[i].bit49)
			gfp |= hi49_gfp_map[i].gfp;
	return gfp;
}

/* ---- work items ------------------------------------------------------- */

struct hi49_work {
	struct list_head node;
	struct work_struct *work;
	work_func_t fn;
};

static LIST_HEAD(hi49_works);

/* the blob's work function, run with a 4.9 thread_info */
static void hi49_work_tramp(struct work_struct *work)
{
	struct hi49_work *h;
	work_func_t fn = NULL;
	unsigned long flags;

	spin_lock_irqsave(&hi49_timer_lock, flags);
	list_for_each_entry(h, &hi49_works, node)
		if (h->work == work)
			fn = h->fn;
	spin_unlock_irqrestore(&hi49_timer_lock, flags);
	HI49_ENTER();
	if (fn)
		fn(work);
}

bool hi49_queue_work_on(int cpu, struct workqueue_struct *wq,
			struct work_struct *work)
{
	struct hi49_work *h;
	unsigned long flags;

	/* 4.9's INIT_WORK() left its own "no pool" value; 7.0 would read it
	 * as a disabled work item and never queue it. */
	atomic_long_cmpxchg(&work->data, WORK49_NO_POOL, WORK_STRUCT_NO_POOL);
	if (work->func != hi49_work_tramp) {
		spin_lock_irqsave(&hi49_timer_lock, flags);
		list_for_each_entry(h, &hi49_works, node)
			if (h->work == work)
				goto found;
		h = kzalloc(sizeof(*h), GFP_ATOMIC);
		if (h) {
			h->work = work;
			list_add(&h->node, &hi49_works);
found:
			h->fn = work->func;
			work->func = hi49_work_tramp;
		}
		spin_unlock_irqrestore(&hi49_timer_lock, flags);
	}
	return queue_work_on(cpu, wq, work);
}
EXPORT_SYMBOL(hi49_queue_work_on);

/* ---- IRQs ------------------------------------------------------------- */

struct hi49_irq {
	struct list_head node;
	unsigned int irq;
	void *dev;
	irq_handler_t handler, thread_fn;
};

static LIST_HEAD(hi49_irqs);

static irqreturn_t hi49_irq_tramp(int irq, void *arg)
{
	struct hi49_irq *h = arg;

	HI49_ENTER_IRQ();
	return h->handler(irq, h->dev);
}

static irqreturn_t hi49_irq_thread_tramp(int irq, void *arg)
{
	struct hi49_irq *h = arg;

	HI49_ENTER();
	return h->thread_fn(irq, h->dev);
}

int hi49_request_threaded_irq(unsigned int irq, irq_handler_t handler,
			      irq_handler_t thread_fn, unsigned long flags,
			      const char *name, void *dev)
{
	struct hi49_irq *h = kzalloc(sizeof(*h), GFP_KERNEL);
	int ret;

	if (!h)
		return -ENOMEM;
	h->irq = irq;
	h->dev = dev;
	h->handler = handler;
	h->thread_fn = thread_fn;
	ret = request_threaded_irq(irq, handler ? hi49_irq_tramp : NULL,
				   thread_fn ? hi49_irq_thread_tramp : NULL,
				   flags, name, h);
	if (ret) {
		kfree(h);
		return ret;
	}
	mutex_lock(&hi49_lock);
	list_add(&h->node, &hi49_irqs);
	mutex_unlock(&hi49_lock);
	return 0;
}
EXPORT_SYMBOL(hi49_request_threaded_irq);

const void *hi49_free_irq(unsigned int irq, void *dev)
{
	struct hi49_irq *h, *found = NULL;
	const void *ret = NULL;

	mutex_lock(&hi49_lock);
	list_for_each_entry(h, &hi49_irqs, node)
		if (h->irq == irq && h->dev == dev) {
			found = h;
			list_del(&h->node);
			break;
		}
	mutex_unlock(&hi49_lock);
	if (found) {
		ret = free_irq(irq, found);
		kfree(found);
	}
	return ret;
}
EXPORT_SYMBOL(hi49_free_irq);

/* ---- module init ------------------------------------------------------ */

/* a blob module's init runs in the insmod task right after COMING */
static int hi49_module_notify(struct notifier_block *nb, unsigned long state,
			      void *data)
{
	if (state == MODULE_STATE_COMING && hi49_is_blob(data))
		HI49_ENTER();
	return NOTIFY_DONE;
}

static struct notifier_block hi49_module_nb = {
	.notifier_call = hi49_module_notify,
};

int hi49_init(void)
{
	return register_module_notifier(&hi49_module_nb);
}

#endif /* >= 5.0 */
