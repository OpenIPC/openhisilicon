// SPDX-License-Identifier: GPL-2.0
/*
 * abi30.c -- run the hi3516cv100 vendor blobs, built against Linux 3.0.8,
 * on a newer kernel by translating the kernel structures they share with it.
 *
 * The 3.0 counterpart of osal_v2_shim/abi49.c (cv200's 4.9 blobs); read
 * that first. Layouts measured with offsetof() against the SDK's 3.0.8 tree
 * and the neo 7.0 tree (ARMv5, UP):
 *
 *                       3.0                      7.0
 *   file_operations     open @44, ioctl @32 ...  open @52, ioctl @40 ...
 *   struct file         private_data @104,       @12, f_flags @20, no
 *                       f_flags @24, f_dentry @12  f_dentry
 *   struct inode        i_rdev @96               @36
 *   vm_area_struct      vm_pgoff @72 ...         @36 ...
 *   miscdevice          36 bytes, mode @32       40 bytes, mode @36
 *   proc_dir_entry      proc_fops @36, data @52, opaque
 *                       read_proc @56, write_proc @60
 *   timer_list          function @16, data @20   function @12, flags @16
 *   tasklet_struct      func @12                 func @16
 *   struct mutex        count @0 (1 = unlocked)  owner @0 (1 = a waiter flag)
 *   rw_semaphore        12 bytes                 16 bytes
 *   ctl_table           36 bytes, .child @16,    32 bytes, no .child
 *                       proc_handler @24
 *   gfp_t               GFP_KERNEL 0xd0          renumbered
 *   INIT_WORK data      512                      WORK_STRUCT_NO_POOL
 *   struct kernel_param 16 bytes                 20 bytes (relink time:
 *                                                scripts/legacy_param.py)
 *
 * thread_info. 3.0 inlines current_thread_info() as "sp & ~(THREAD_SIZE-1)"
 * and reads preempt_count (+4, in_atomic tests), addr_limit (+8, access_ok)
 * and task (+12, current). 7.0 ARM has THREAD_INFO_IN_TASK: the bottom of
 * the stack holds only STACK_END_MAGIC. Worse, 3.0's wait_event*() inline
 * DEFINE_WAIT (wait->private = current) and signal_pending(current), which
 * reads current->stack (+4) and then its ->flags: with the real 7.0 task,
 * +4 is its preempt_count and the blob dereferences NULL.
 *
 * So every entry into blob code that this file controls first writes a 3.0
 * thread_info at the bottom of the stack it runs on (hi30_ti_enter()), whose
 * task is a small fake one higher up the same stack:
 *
 *   +0    STACK_END_MAGIC               (the kernel's; left alone)
 *   +4    preempt_count                 0 on task stacks, else in_atomic()
 *   +8    addr_limit                    TASK_SIZE (USER_DS)
 *   +12   task         --> +128
 *   +128  fake task: state
 *   +132             stack --> +136
 *   +136  fake thread_info flags         TIF_SIGPENDING mirror
 *   +140  magic
 *   +144  the real task
 *   +292  fake task->mm (+164)  --> +336, or NULL for kernel threads
 *   +328  fake task->pid (+200), +332 ->tgid (+204)
 *
 * mm: mmz's remap ioctl takes &current->mm->mmap_sem (redirected to a twin
 * rwsem keyed by that address; vm_mmap takes the real lock) and records
 * current->pid; the fake mm is only an address.
 *
 * The blobs never read the fake task's fields beyond that; the kernel only
 * meets it as wait->private, so autoremove_wake_function and prepare_to_wait
 * are redirected (below) to swap the real task in and refresh the signal
 * mirror -- 3.0's __wait_event_interruptible calls prepare_to_wait before
 * every signal_pending test. The 128 bytes stay clear of the 3.0
 * thread_info fields blobs touch (rc writes cpu_domain at +24); a kernel
 * stack that deep is overflowing anyway.
 *
 * Entries: file and misc operations, proc entries, timers and tasklets
 * (softirq), IRQ handlers, work items, and module init (a module notifier on
 * MODULE_STATE_COMING for the blob modules, HI30_BLOB_MODULES).
 *
 * IRQ numbers: the blobs pass the VIC line, as 3.0's mach-hi3518 numbered
 * them; on a DT kernel that is a hwirq, mapped through the VIC's domain.
 *
 * None of this is built for the 3.0 kernel itself (the _lite boards).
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
#include <linux/rwsem.h>
#include <linux/spinlock.h>
#include <linux/miscdevice.h>
#include <linux/timer.h>
#include <linux/interrupt.h>
#include <linux/irqdomain.h>
#include <linux/of.h>
#include <linux/workqueue.h>
#include <linux/proc_fs.h>
#include <linux/sysctl.h>
#include <linux/uaccess.h>
#include <linux/sched/signal.h>
#include <linux/sched/task_stack.h>
#include <linux/wait.h>
#include "abi30.h"

/* ---- 3.0.8 layouts (hi3516cv100 SDK kernel, ARMv5, !SMP) ------------- */

#define FOPS30_OWNER		0
#define FOPS30_LLSEEK		4
#define FOPS30_READ		8
#define FOPS30_WRITE		12
#define FOPS30_POLL		28
#define FOPS30_UNLOCKED_IOCTL	32
#define FOPS30_MMAP		40
#define FOPS30_OPEN		44
#define FOPS30_RELEASE		52

#define FILE30_SIZE		120
#define FILE30_F_DENTRY		12	/* f_path.dentry */
#define FILE30_F_OP		16
#define FILE30_F_COUNT		20
#define FILE30_F_FLAGS		24
#define FILE30_F_MODE		28
#define FILE30_F_POS		32
#define FILE30_PRIVATE_DATA	104

#define DENTRY30_D_INODE	32
#define DENTRY30_SIZE		40	/* enough to reach d_inode */

#define INODE30_SIZE		296
#define INODE30_I_RDEV		96
#define INODE30_I_PRIVATE	292
/* struct proc_inode: pde @12, vfs_inode @32 -- 3.0's PDE(inode) */
#define PROC_INODE30_PDE	12
#define PROC_INODE30_VFS_INODE	32

#define VMA30_SIZE		84
#define VMA30_VM_MM		0
#define VMA30_VM_START		4
#define VMA30_VM_END		8
#define VMA30_VM_PAGE_PROT	20
#define VMA30_VM_FLAGS		24
#define VMA30_VM_OPS		68
#define VMA30_VM_PGOFF		72
#define VMA30_VM_FILE		76
#define VMA30_VM_PRIVATE_DATA	80

#define MISC30_MINOR		0
#define MISC30_NAME		4
#define MISC30_FOPS		8
#define MISC30_THIS_DEVICE	24
#define MISC30_NODENAME		28
#define MISC30_MODE		32

#define PDE30_SIZE		88
#define PDE30_PROC_FOPS		36
#define PDE30_DATA		52
#define PDE30_READ_PROC		56
#define PDE30_WRITE_PROC	60

#define TIMER30_ENTRY_NEXT	0	/* timer_pending(): entry.next != NULL */
#define TIMER30_EXPIRES		8
#define TIMER30_FUNCTION	16
#define TIMER30_DATA		20

#define TASKLET30_STATE		4
#define TASKLET30_COUNT		8
#define TASKLET30_FUNC		12
#define TASKLET30_DATA		16

#define CTL30_SIZE		36
#define CTL30_PROCNAME		0
#define CTL30_DATA		4
#define CTL30_MAXLEN		8
#define CTL30_MODE		12
#define CTL30_CHILD		16
#define CTL30_PROC_HANDLER	24
#define CTL30_EXTRA1		28
#define CTL30_EXTRA2		32

#define WORK30_INIT_DATA	512UL	/* 3.0's WORK_STRUCT_NO_CPU */

/* thread_info at the stack bottom, and the fake task above it */
#define TI30_PREEMPT		4
#define TI30_ADDR_LIMIT		8
#define TI30_TASK		12
#define FAKE30_TASK		128
#define FAKE30_STACK		(FAKE30_TASK + 4)
#define FAKE30_FLAGS		(FAKE30_TASK + 8)
#define FAKE30_MAGIC		(FAKE30_TASK + 12)
#define FAKE30_REAL		(FAKE30_TASK + 16)
#define FAKE30_MM_PTR		(FAKE30_TASK + 164)	/* 3.0 task->mm */
#define FAKE30_PID		(FAKE30_TASK + 200)	/* 3.0 task->pid */
#define FAKE30_TGID		(FAKE30_TASK + 204)	/* 3.0 task->tgid */
#define FAKE30_MM		336	/* fake mm: only its address is used */
#define HI30_FAKE_MAGIC		0x68693330	/* "hi30" */

/* ---- field access --------------------------------------------------- */

#define AT(base, off)		((void *)((char *)(base) + (off)))
#define PTR30(base, off)	(*(void **)AT(base, off))
#define U32_30(base, off)	(*(u32 *)AT(base, off))

typedef int (*open30_t)(void *inode30, void *file30);
typedef long (*ioctl30_t)(void *file30, unsigned int cmd, unsigned long arg);
typedef unsigned int (*poll30_t)(void *file30, poll_table *pt);
typedef int (*mmap30_t)(void *file30, void *vma30);
typedef ssize_t (*read30_t)(void *file30, char __user *buf, size_t n,
			    loff_t *pos);
typedef ssize_t (*write30_t)(void *file30, const char __user *buf, size_t n,
			     loff_t *pos);
typedef loff_t (*llseek30_t)(void *file30, loff_t off, int whence);

/* ---- thread_info ------------------------------------------------------ */

static inline char *hi30_stack_bottom(void)
{
	unsigned long sp;

	asm volatile("mov %0, sp" : "=r"(sp));
	return (char *)(sp & ~(THREAD_SIZE - 1));
}

static inline void hi30_sync_signal(char *bottom)
{
	U32_30(bottom, FAKE30_FLAGS) = signal_pending(current) ? 1 : 0;
}

/* Before running blob code on this stack: see the comment at the top. */
static void hi30_ti_enter(unsigned int preempt)
{
	char *bottom = hi30_stack_bottom();

	U32_30(bottom, TI30_PREEMPT) = preempt;
	U32_30(bottom, TI30_ADDR_LIMIT) = TASK_SIZE;
	PTR30(bottom, TI30_TASK) = AT(bottom, FAKE30_TASK);
	U32_30(bottom, FAKE30_TASK) = 0;
	PTR30(bottom, FAKE30_STACK) = AT(bottom, FAKE30_FLAGS);
	U32_30(bottom, FAKE30_MAGIC) = HI30_FAKE_MAGIC;
	PTR30(bottom, FAKE30_REAL) = current;
	PTR30(bottom, FAKE30_MM_PTR) = current->mm ? AT(bottom, FAKE30_MM) : NULL;
	U32_30(bottom, FAKE30_PID) = current->pid;
	U32_30(bottom, FAKE30_TGID) = current->tgid;
	hi30_sync_signal(bottom);
}

#define HI30_ENTER()	hi30_ti_enter(0)
#define HI30_ENTER_IRQ() hi30_ti_enter(HARDIRQ_OFFSET)
#define HI30_ENTER_BH()	hi30_ti_enter(SOFTIRQ_OFFSET)

/* A blob's "current", as seen by the kernel, back to the real task. */
static struct task_struct *hi30_real_task(void *fake)
{
	char *f = (char *)fake - FAKE30_TASK;

	if (fake && U32_30(f, FAKE30_MAGIC) == HI30_FAKE_MAGIC)
		return PTR30(f, FAKE30_REAL);
	return fake;
}

void hi30_prepare_to_wait(struct wait_queue_head *wq,
			  struct wait_queue_entry *wait, int state)
{
	prepare_to_wait(wq, wait, state);
	hi30_sync_signal(hi30_stack_bottom());
}
EXPORT_SYMBOL(hi30_prepare_to_wait);

int hi30_autoremove_wake_function(struct wait_queue_entry *wait,
				  unsigned int mode, int sync, void *key)
{
	void *fake = wait->private;
	int ret;

	wait->private = hi30_real_task(fake);
	ret = autoremove_wake_function(wait, mode, sync, key);
	wait->private = fake;
	return ret;
}
EXPORT_SYMBOL(hi30_autoremove_wake_function);

/* ---- file operations -------------------------------------------------- */

struct hi30_bridge {
	struct list_head node;
	const void *fops30;
	struct file_operations fops;
};

/* proc_inode prefix directly before the inode: PDE(inode) works */
#define HI30_FILE_MAGIC 0x66693330	/* "fi30" */

struct hi30_file {
	u64 file30[FILE30_SIZE / 8];	/* first: the blob gets this address */
	u64 dentry30[DENTRY30_SIZE / 8];
	u64 pinode30[PROC_INODE30_VFS_INODE / 8];
	u64 inode30[INODE30_SIZE / 8];
	const void *fops30;
	u32 magic;
	struct file *real;
};

struct hi30_misc {
	struct list_head node;
	void *misc30;
	struct miscdevice md;
};

static LIST_HEAD(hi30_bridges);
static LIST_HEAD(hi30_miscs);
static DEFINE_MUTEX(hi30_lock);

static inline const void *hi30_fops30_of(struct file *file)
{
	return container_of(file->f_op, struct hi30_bridge, fops)->fops30;
}

static inline void hi30_sync_in(struct hi30_file *hf, struct file *file)
{
	U32_30(hf->file30, FILE30_F_FLAGS) = file->f_flags;
	*(loff_t *)AT(hf->file30, FILE30_F_POS) = file->f_pos;
}

/* 3.0 views of @file and @inode; @pde is what PDE(inode) should return */
static void hi30_file_init(struct hi30_file *hf, const void *fops30,
			   struct inode *inode, struct file *file, void *pde)
{
	hf->fops30 = fops30;
	hf->magic = HI30_FILE_MAGIC;
	hf->real = file;
	U32_30(hf->inode30, INODE30_I_RDEV) = inode->i_rdev;
	PTR30(hf->inode30, INODE30_I_PRIVATE) = inode->i_private;
	PTR30(hf->pinode30, PROC_INODE30_PDE) = pde;
	PTR30(hf->dentry30, DENTRY30_D_INODE) = hf->inode30;
	PTR30(hf->file30, FILE30_F_DENTRY) = hf->dentry30;
	PTR30(hf->file30, FILE30_F_OP) = (void *)fops30;
	U32_30(hf->file30, FILE30_F_COUNT) = 1;
	U32_30(hf->file30, FILE30_F_MODE) = (__force u32)file->f_mode;
	hi30_sync_in(hf, file);
}

/* A blob handing "its" file back to the kernel (do_mmap_pgoff) */
struct file *hi30_real_file(void *file30)
{
	struct hi30_file *hf = file30;

	return file30 && hf->magic == HI30_FILE_MAGIC ? hf->real : file30;
}

static int hi30_open(struct inode *inode, struct file *file)
{
	const void *fops30 = hi30_fops30_of(file);
	open30_t open30 = PTR30(fops30, FOPS30_OPEN);
	struct hi30_file *hf;
	struct hi30_misc *m;
	void *misc30 = NULL;
	int ret;

	HI30_ENTER();
	/* misc_open() left our struct miscdevice here; 3.0's left the blob's */
	if (file->private_data) {
		mutex_lock(&hi30_lock);
		list_for_each_entry(m, &hi30_miscs, node)
			if (file->private_data == &m->md)
				misc30 = m->misc30;
		mutex_unlock(&hi30_lock);
	}
	hf = kzalloc(sizeof(*hf), GFP_KERNEL);
	if (!hf)
		return -ENOMEM;
	hi30_file_init(hf, fops30, inode, file, NULL);
	PTR30(hf->file30, FILE30_PRIVATE_DATA) = misc30;
	file->private_data = hf;
	if (open30) {
		ret = open30(hf->inode30, hf->file30);
		if (ret) {
			file->private_data = NULL;
			kfree(hf);
			return ret;
		}
	}
	return 0;
}

static int hi30_release(struct inode *inode, struct file *file)
{
	struct hi30_file *hf = file->private_data;
	open30_t release30 = PTR30(hf->fops30, FOPS30_RELEASE);
	int ret = 0;

	HI30_ENTER();
	if (release30)
		ret = release30(hf->inode30, hf->file30);
	kfree(hf);
	return ret;
}

static long hi30_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct hi30_file *hf = file->private_data;
	ioctl30_t ioctl30 = PTR30(hf->fops30, FOPS30_UNLOCKED_IOCTL);

	HI30_ENTER();
	hi30_sync_in(hf, file);
	return ioctl30(hf->file30, cmd, arg);
}

static ssize_t hi30_read(struct file *file, char __user *buf, size_t n,
			 loff_t *pos)
{
	struct hi30_file *hf = file->private_data;
	read30_t read30 = PTR30(hf->fops30, FOPS30_READ);

	HI30_ENTER();
	hi30_sync_in(hf, file);
	return read30(hf->file30, buf, n, pos);
}

static ssize_t hi30_write(struct file *file, const char __user *buf,
			  size_t n, loff_t *pos)
{
	struct hi30_file *hf = file->private_data;
	write30_t write30 = PTR30(hf->fops30, FOPS30_WRITE);

	HI30_ENTER();
	hi30_sync_in(hf, file);
	return write30(hf->file30, buf, n, pos);
}

static loff_t hi30_llseek(struct file *file, loff_t off, int whence)
{
	struct hi30_file *hf = file->private_data;
	llseek30_t llseek30 = PTR30(hf->fops30, FOPS30_LLSEEK);
	loff_t ret;

	HI30_ENTER();
	hi30_sync_in(hf, file);
	ret = llseek30(hf->file30, off, whence);
	if (ret >= 0)
		file->f_pos = *(loff_t *)AT(hf->file30, FILE30_F_POS);
	return ret;
}

/*
 * 3.0's inline poll_wait() calls p->qproc(file30, wq, p) whenever p is
 * non-NULL; the kernel's __pollwait() must get the real file, and a table
 * without _qproc is passed as NULL, as 3.0 expected.
 */
struct hi30_pt {
	poll_table pt;
	struct file *file;
	poll_table *real;
};

static void hi30_qproc(struct file *file30, wait_queue_head_t *wq,
		       poll_table *p)
{
	struct hi30_pt *h = container_of(p, struct hi30_pt, pt);

	h->real->_qproc(h->file, wq, h->real);
}

static __poll_t hi30_poll(struct file *file, poll_table *pt)
{
	struct hi30_file *hf = file->private_data;
	poll30_t poll30 = PTR30(hf->fops30, FOPS30_POLL);
	struct hi30_pt h;

	HI30_ENTER();
	hi30_sync_in(hf, file);
	if (!pt || !pt->_qproc)
		return (__force __poll_t)poll30(hf->file30, NULL);
	h.pt._qproc = hi30_qproc;
	h.pt._key = pt->_key;
	h.file = file;
	h.real = pt;
	return (__force __poll_t)poll30(hf->file30, &h.pt);
}

#define HI30_VMA_MAGIC 0x76616133	/* "vma3" */

struct hi30_vma {
	u64 vma30[VMA30_SIZE / 8 + 1];	/* first: the blob gets this address */
	u32 magic;
	struct vm_area_struct *real;
};

static int hi30_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct hi30_file *hf = file->private_data;
	mmap30_t mmap30 = PTR30(hf->fops30, FOPS30_MMAP);
	struct hi30_vma h = { .magic = HI30_VMA_MAGIC, .real = vma };
	int ret;

	HI30_ENTER();
	PTR30(h.vma30, VMA30_VM_MM) = vma->vm_mm;
	U32_30(h.vma30, VMA30_VM_START) = vma->vm_start;
	U32_30(h.vma30, VMA30_VM_END) = vma->vm_end;
	U32_30(h.vma30, VMA30_VM_PAGE_PROT) = pgprot_val(vma->vm_page_prot);
	U32_30(h.vma30, VMA30_VM_FLAGS) = vma->vm_flags;
	U32_30(h.vma30, VMA30_VM_PGOFF) = vma->vm_pgoff;
	PTR30(h.vma30, VMA30_VM_FILE) = hf->file30;
	PTR30(h.vma30, VMA30_VM_PRIVATE_DATA) = vma->vm_private_data;
	hi30_sync_in(hf, file);
	ret = mmap30(hf->file30, h.vma30);
	if (PTR30(h.vma30, VMA30_VM_OPS))
		pr_warn_once("abi30: a blob set vm_ops in mmap; not translated\n");
	h.magic = 0;
	return ret;
}

int hi30_remap_pfn_range(void *vma30, unsigned long addr, unsigned long pfn,
			 unsigned long size, pgprot_t prot)
{
	struct hi30_vma *h = vma30;

	if (WARN_ON_ONCE(h->magic != HI30_VMA_MAGIC))
		return -EINVAL;
	return remap_pfn_range(h->real, addr, pfn, size, prot);
}
EXPORT_SYMBOL(hi30_remap_pfn_range);

static const struct file_operations *hi30_fops(const void *fops30)
{
	struct hi30_bridge *b;

	if (!fops30)
		return NULL;
	mutex_lock(&hi30_lock);
	list_for_each_entry(b, &hi30_bridges, node)
		if (b->fops30 == fops30)
			goto out;
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		goto out;
	b->fops30 = fops30;
	b->fops.owner = PTR30(fops30, FOPS30_OWNER);
	b->fops.open = hi30_open;
	b->fops.release = hi30_release;
	if (PTR30(fops30, FOPS30_UNLOCKED_IOCTL))
		b->fops.unlocked_ioctl = hi30_ioctl;
	if (PTR30(fops30, FOPS30_POLL))
		b->fops.poll = hi30_poll;
	if (PTR30(fops30, FOPS30_MMAP))
		b->fops.mmap = hi30_mmap;
	if (PTR30(fops30, FOPS30_READ))
		b->fops.read = hi30_read;
	if (PTR30(fops30, FOPS30_WRITE))
		b->fops.write = hi30_write;
	if (PTR30(fops30, FOPS30_LLSEEK))
		b->fops.llseek = hi30_llseek;
	list_add(&b->node, &hi30_bridges);
out:
	mutex_unlock(&hi30_lock);
	return b ? &b->fops : NULL;
}

/* ---- misc devices ----------------------------------------------------- */

int hi30_misc_register(void *misc30)
{
	struct hi30_misc *m = kzalloc(sizeof(*m), GFP_KERNEL);
	int ret;

	if (!m)
		return -ENOMEM;
	m->misc30 = misc30;
	m->md.minor = (int)U32_30(misc30, MISC30_MINOR);
	m->md.name = PTR30(misc30, MISC30_NAME);
	m->md.fops = hi30_fops(PTR30(misc30, MISC30_FOPS));
	m->md.nodename = PTR30(misc30, MISC30_NODENAME);
	m->md.mode = *(u16 *)AT(misc30, MISC30_MODE);
	if (!m->md.fops) {
		kfree(m);
		return -ENOMEM;
	}
	ret = misc_register(&m->md);
	if (ret) {
		kfree(m);
		return ret;
	}
	U32_30(misc30, MISC30_MINOR) = m->md.minor;
	PTR30(misc30, MISC30_THIS_DEVICE) = m->md.this_device;
	mutex_lock(&hi30_lock);
	list_add(&m->node, &hi30_miscs);
	mutex_unlock(&hi30_lock);
	return 0;
}
EXPORT_SYMBOL(hi30_misc_register);

int hi30_misc_deregister(void *misc30)
{
	struct hi30_misc *m, *found = NULL;

	mutex_lock(&hi30_lock);
	list_for_each_entry(m, &hi30_miscs, node)
		if (m->misc30 == misc30) {
			found = m;
			list_del(&m->node);
			break;
		}
	mutex_unlock(&hi30_lock);
	if (!found)
		return -EINVAL;
	misc_deregister(&found->md);
	kfree(found);
	return 0;
}
EXPORT_SYMBOL(hi30_misc_deregister);

/* ---- proc ------------------------------------------------------------- */

/*
 * create_proc_entry() hands the blob a 3.0 struct proc_dir_entry to fill in
 * (proc_fops/data/read_proc/write_proc, at 3.0 offsets); the real entry
 * dispatches to whatever it filled in.
 */
typedef int (*read_proc30_t)(char *page, char **start, off_t off, int count,
			     int *eof, void *data);
typedef int (*write_proc30_t)(struct file *file, const char __user *buf,
			      unsigned long count, void *data);

struct hi30_pde {
	u64 pde30[PDE30_SIZE / 8];	/* first: the blob gets this address */
	struct proc_dir_entry *real;
};

struct hi30_proc_file {
	struct hi30_file hf;		/* inode30 with PDE(inode) */
	void *seq_private;		/* real file's private_data */
};

static int hi30_proc_open(struct inode *inode, struct file *file)
{
	struct hi30_pde *p = pde_data(inode);
	const void *fops30 = PTR30(p->pde30, PDE30_PROC_FOPS);
	struct hi30_proc_file *pf;
	open30_t open30;
	int ret = 0;

	HI30_ENTER();
	pf = kzalloc(sizeof(*pf), GFP_KERNEL);
	if (!pf)
		return -ENOMEM;
	hi30_file_init(&pf->hf, fops30, inode, file, p->pde30);
	open30 = fops30 ? PTR30(fops30, FOPS30_OPEN) : NULL;
	/*
	 * seq_file opens (single_open, seq_open) work on the real file: the
	 * kernel's seq_read & co. read it back. Blob code that only reaches
	 * the inode gets the 3.0 one, so PDE(inode)->data resolves.
	 */
	if (open30)
		ret = open30(pf->hf.inode30, file);
	if (ret) {
		kfree(pf);
		return ret;
	}
	pf->seq_private = file->private_data;
	file->private_data = pf;
	return 0;
}

static struct hi30_proc_file *hi30_proc_enter(struct file *file)
{
	struct hi30_proc_file *pf = file->private_data;

	file->private_data = pf->seq_private;	/* seq_file's own */
	return pf;
}

static void hi30_proc_leave(struct file *file, struct hi30_proc_file *pf)
{
	pf->seq_private = file->private_data;
	file->private_data = pf;
}

static ssize_t hi30_proc_read(struct file *file, char __user *buf,
			      size_t n, loff_t *pos)
{
	struct hi30_pde *p = pde_data(file_inode(file));
	const void *fops30 = PTR30(p->pde30, PDE30_PROC_FOPS);
	read_proc30_t rp = PTR30(p->pde30, PDE30_READ_PROC);
	struct hi30_proc_file *pf;
	ssize_t ret;

	HI30_ENTER();
	if (fops30 && PTR30(fops30, FOPS30_READ)) {
		read30_t read30 = PTR30(fops30, FOPS30_READ);

		pf = hi30_proc_enter(file);
		ret = read30(file, buf, n, pos);
		hi30_proc_leave(file, pf);
		return ret;
	}
	if (rp) {
		char *page = (char *)__get_free_page(GFP_KERNEL), *start = NULL;
		int eof = 0, len;

		if (!page)
			return -ENOMEM;
		len = rp(page, &start, *pos, min_t(size_t, n, PAGE_SIZE),
			 &eof, PTR30(p->pde30, PDE30_DATA));
		if (len > 0) {
			if (!start)
				start = page + *pos;	/* 3.0's "start == NULL" */
			if (copy_to_user(buf, start, len))
				len = -EFAULT;
			else
				*pos += len;
		}
		free_page((unsigned long)page);
		return len;
	}
	return -EIO;
}

static ssize_t hi30_proc_write(struct file *file, const char __user *buf,
			       size_t n, loff_t *pos)
{
	struct hi30_pde *p = pde_data(file_inode(file));
	const void *fops30 = PTR30(p->pde30, PDE30_PROC_FOPS);
	write_proc30_t wp = PTR30(p->pde30, PDE30_WRITE_PROC);
	struct hi30_proc_file *pf;
	ssize_t ret;

	HI30_ENTER();
	if (fops30 && PTR30(fops30, FOPS30_WRITE)) {
		write30_t write30 = PTR30(fops30, FOPS30_WRITE);

		pf = hi30_proc_enter(file);
		ret = write30(file, buf, n, pos);
		hi30_proc_leave(file, pf);
		return ret;
	}
	if (wp)
		return wp(file, buf, n, PTR30(p->pde30, PDE30_DATA));
	return -EIO;
}

static loff_t hi30_proc_lseek(struct file *file, loff_t off, int whence)
{
	struct hi30_pde *p = pde_data(file_inode(file));
	const void *fops30 = PTR30(p->pde30, PDE30_PROC_FOPS);
	struct hi30_proc_file *pf;
	loff_t ret;

	if (!fops30 || !PTR30(fops30, FOPS30_LLSEEK))
		return default_llseek(file, off, whence);
	HI30_ENTER();
	pf = hi30_proc_enter(file);
	ret = ((llseek30_t)PTR30(fops30, FOPS30_LLSEEK))(file, off, whence);
	hi30_proc_leave(file, pf);
	return ret;
}

static int hi30_proc_release(struct inode *inode, struct file *file)
{
	struct hi30_pde *p = pde_data(inode);
	const void *fops30 = PTR30(p->pde30, PDE30_PROC_FOPS);
	struct hi30_proc_file *pf = hi30_proc_enter(file);
	int ret = 0;

	HI30_ENTER();
	if (fops30 && PTR30(fops30, FOPS30_RELEASE))
		ret = ((open30_t)PTR30(fops30, FOPS30_RELEASE))(pf->hf.inode30,
							       file);
	kfree(pf);
	return ret;
}

static const struct proc_ops hi30_proc_ops = {
	.proc_open	= hi30_proc_open,
	.proc_read	= hi30_proc_read,
	.proc_write	= hi30_proc_write,
	.proc_lseek	= hi30_proc_lseek,
	.proc_release	= hi30_proc_release,
};

void *hi30_create_proc_entry(const char *name, umode_t mode,
			     struct proc_dir_entry *parent)
{
	struct hi30_pde *p = kzalloc(sizeof(*p), GFP_KERNEL);

	if (!p)
		return NULL;
	/* 3.0: a mode without type bits is a regular file */
	if (!(mode & S_IFMT))
		mode |= S_IFREG;
	if (!(mode & 0777))
		mode |= 0444;
	p->real = proc_create_data(name, mode, parent, &hi30_proc_ops, p);
	if (!p->real) {
		kfree(p);
		return NULL;
	}
	return p->pde30;
}
EXPORT_SYMBOL(hi30_create_proc_entry);

/* ---- sysctl ----------------------------------------------------------- */

/* Same scheme as abi49's walker; 3.0 has .parent and no .poll. */
struct ctl_table_header *hi30_register_sysctl(const char *path,
					      const void *table30)
{
	struct ctl_table_header *first = NULL, *h;
	struct ctl_table *t;
	const char *e;
	int n = 0, j;

	for (e = table30; PTR30(e, CTL30_PROCNAME); e += CTL30_SIZE)
		if (!PTR30(e, CTL30_CHILD))
			n++;
	if (n) {
		t = kcalloc(n + 1, sizeof(*t), GFP_KERNEL);
		if (!t)
			return NULL;
		for (e = table30, j = 0; PTR30(e, CTL30_PROCNAME); e += CTL30_SIZE) {
			if (PTR30(e, CTL30_CHILD))
				continue;
			t[j].procname = PTR30(e, CTL30_PROCNAME);
			t[j].data = PTR30(e, CTL30_DATA);
			t[j].maxlen = (int)U32_30(e, CTL30_MAXLEN);
			t[j].mode = *(u16 *)AT(e, CTL30_MODE);
			t[j].proc_handler = PTR30(e, CTL30_PROC_HANDLER);
			t[j].extra1 = PTR30(e, CTL30_EXTRA1);
			t[j].extra2 = PTR30(e, CTL30_EXTRA2);
			j++;
		}
		first = register_sysctl_sz(path, t, n);
		if (!first)
			kfree(t);
	}
	for (e = table30; PTR30(e, CTL30_PROCNAME); e += CTL30_SIZE) {
		char *sub;

		if (!PTR30(e, CTL30_CHILD))
			continue;
		sub = *path ? kasprintf(GFP_KERNEL, "%s/%s", path,
					(char *)PTR30(e, CTL30_PROCNAME))
			    : kstrdup(PTR30(e, CTL30_PROCNAME), GFP_KERNEL);
		if (!sub)
			continue;
		h = hi30_register_sysctl(sub, PTR30(e, CTL30_CHILD));
		kfree(sub);
		if (!first)
			first = h;
	}
	return first;
}

/* ---- allocation flags ------------------------------------------------- */

static const struct { u32 bit30; gfp_t gfp; } hi30_gfp_map[] = {
	{ 0x1,      __GFP_DMA },
	{ 0x2,      __GFP_HIGHMEM },
	{ 0x8,      __GFP_MOVABLE },
	{ 0x10,     __GFP_DIRECT_RECLAIM | __GFP_KSWAPD_RECLAIM }, /* WAIT */
	{ 0x20,     __GFP_HIGH },
	{ 0x40,     __GFP_IO },
	{ 0x80,     __GFP_FS },
	{ 0x200,    __GFP_NOWARN },
	{ 0x400,    __GFP_RETRY_MAYFAIL },	/* REPEAT */
	{ 0x800,    __GFP_NOFAIL },
	{ 0x1000,   __GFP_NORETRY },
	{ 0x4000,   __GFP_COMP },
	{ 0x8000,   __GFP_ZERO },
	{ 0x10000,  __GFP_NOMEMALLOC },
	{ 0x20000,  __GFP_HARDWALL },
	{ 0x40000,  __GFP_THISNODE },
	{ 0x80000,  __GFP_RECLAIMABLE },
};

/* 3.0's GFP_ATOMIC is just __GFP_HIGH; 7.0 adds kswapd unless told not to */
gfp_t hi30_gfp(u32 flags30)
{
	gfp_t gfp = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(hi30_gfp_map); i++)
		if (flags30 & hi30_gfp_map[i].bit30)
			gfp |= hi30_gfp_map[i].gfp;
	if (!(flags30 & 0x400000))	/* __GFP_NO_KSWAPD */
		gfp |= __GFP_KSWAPD_RECLAIM;
	return gfp;
}

/* ---- timers ----------------------------------------------------------- */

struct hi30_timer {
	struct list_head node;
	void *timer30;
	struct timer_list t;
};

static LIST_HEAD(hi30_timers);
static DEFINE_SPINLOCK(hi30_spin);

static void hi30_timer_fn(struct timer_list *t)
{
	struct hi30_timer *h = container_of(t, struct hi30_timer, t);
	void (*fn)(unsigned long) = PTR30(h->timer30, TIMER30_FUNCTION);

	PTR30(h->timer30, TIMER30_ENTRY_NEXT) = NULL;
	HI30_ENTER_BH();
	fn(U32_30(h->timer30, TIMER30_DATA));
}

static struct hi30_timer *hi30_timer_get(void *timer30)
{
	struct hi30_timer *h;
	unsigned long flags;

	spin_lock_irqsave(&hi30_spin, flags);
	list_for_each_entry(h, &hi30_timers, node)
		if (h->timer30 == timer30)
			goto out;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (h) {
		h->timer30 = timer30;
		timer_setup(&h->t, hi30_timer_fn, 0);
		list_add(&h->node, &hi30_timers);
	}
out:
	spin_unlock_irqrestore(&hi30_spin, flags);
	return h;
}

void hi30_init_timer_key(void *timer30, const char *name, void *key)
{
	memset(timer30, 0, TIMER30_EXPIRES);	/* entry: not pending */
	hi30_timer_get(timer30);
}
EXPORT_SYMBOL(hi30_init_timer_key);

int hi30_mod_timer(void *timer30, unsigned long expires)
{
	struct hi30_timer *h = hi30_timer_get(timer30);

	if (WARN_ON_ONCE(!h))
		return 0;
	U32_30(timer30, TIMER30_EXPIRES) = expires;
	PTR30(timer30, TIMER30_ENTRY_NEXT) = (void *)1;
	return mod_timer(&h->t, expires);
}
EXPORT_SYMBOL(hi30_mod_timer);

void hi30_add_timer(void *timer30)
{
	hi30_mod_timer(timer30, U32_30(timer30, TIMER30_EXPIRES));
}
EXPORT_SYMBOL(hi30_add_timer);

int hi30_del_timer(void *timer30)
{
	struct hi30_timer *h = hi30_timer_get(timer30);

	PTR30(timer30, TIMER30_ENTRY_NEXT) = NULL;
	return h ? timer_delete(&h->t) : 0;
}
EXPORT_SYMBOL(hi30_del_timer);

/* ---- tasklets --------------------------------------------------------- */

struct hi30_tasklet {
	struct list_head node;
	void *tasklet30;
	struct tasklet_struct t;
};

static LIST_HEAD(hi30_tasklets);

static void hi30_tasklet_fn(unsigned long arg)
{
	struct hi30_tasklet *h = (void *)arg;
	void (*fn)(unsigned long) = PTR30(h->tasklet30, TASKLET30_FUNC);

	/* the blob's inline tasklet_schedule() set this on its own copy */
	clear_bit(TASKLET_STATE_SCHED, AT(h->tasklet30, TASKLET30_STATE));
	HI30_ENTER_BH();
	fn(U32_30(h->tasklet30, TASKLET30_DATA));
}

static struct hi30_tasklet *hi30_tasklet_get(void *tasklet30)
{
	struct hi30_tasklet *h;
	unsigned long flags;

	spin_lock_irqsave(&hi30_spin, flags);
	list_for_each_entry(h, &hi30_tasklets, node)
		if (h->tasklet30 == tasklet30)
			goto out;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (h) {
		h->tasklet30 = tasklet30;
		tasklet_init(&h->t, hi30_tasklet_fn, (unsigned long)h);
		list_add(&h->node, &hi30_tasklets);
	}
out:
	spin_unlock_irqrestore(&hi30_spin, flags);
	return h;
}

void hi30_tasklet_init(void *tasklet30, void (*func)(unsigned long),
		       unsigned long data)
{
	memset(tasklet30, 0, TASKLET30_FUNC);	/* next, state, count */
	PTR30(tasklet30, TASKLET30_FUNC) = func;
	U32_30(tasklet30, TASKLET30_DATA) = data;
	hi30_tasklet_get(tasklet30);
}
EXPORT_SYMBOL(hi30_tasklet_init);

void hi30___tasklet_schedule(void *tasklet30)
{
	struct hi30_tasklet *h = hi30_tasklet_get(tasklet30);

	if (WARN_ON_ONCE(!h))
		return;
	tasklet_schedule(&h->t);
}
EXPORT_SYMBOL(hi30___tasklet_schedule);

void hi30_tasklet_kill(void *tasklet30)
{
	struct hi30_tasklet *h = hi30_tasklet_get(tasklet30);

	if (h)
		tasklet_kill(&h->t);
	clear_bit(TASKLET_STATE_SCHED, AT(tasklet30, TASKLET30_STATE));
}
EXPORT_SYMBOL(hi30_tasklet_kill);

/* ---- locks ------------------------------------------------------------ */

/*
 * A 3.0 DEFINE_MUTEX is { count = 1, wait_list = itself }: same size and
 * wait_list offset as 7.0's, but 7.0 reads word 0 as the owner (1 = a flag
 * bit). Turn a never-used one into an unlocked 7.0 mutex in place.
 */
static void hi30_mutex_fix(struct mutex *m)
{
	atomic_long_cmpxchg((atomic_long_t *)m, 1, 0);
}

void hi30_mutex_lock(struct mutex *m)
{
	hi30_mutex_fix(m);
	mutex_lock(m);
}
EXPORT_SYMBOL(hi30_mutex_lock);

void hi30_mutex_unlock(struct mutex *m)
{
	mutex_unlock(m);
}
EXPORT_SYMBOL(hi30_mutex_unlock);

/* 3.0's rw_semaphore is 12 bytes, 7.0's 16: a modern twin per object */
struct hi30_rwsem {
	struct list_head node;
	void *rwsem30;
	struct rw_semaphore sem;
};

static LIST_HEAD(hi30_rwsems);

static struct rw_semaphore *hi30_rwsem_get(void *rwsem30)
{
	struct hi30_rwsem *h;
	unsigned long flags;

	spin_lock_irqsave(&hi30_spin, flags);
	list_for_each_entry(h, &hi30_rwsems, node)
		if (h->rwsem30 == rwsem30)
			goto out;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (h) {
		h->rwsem30 = rwsem30;
		init_rwsem(&h->sem);
		list_add(&h->node, &hi30_rwsems);
	}
out:
	spin_unlock_irqrestore(&hi30_spin, flags);
	return h ? &h->sem : NULL;
}

void hi30_down_write(void *rwsem30)
{
	down_write(hi30_rwsem_get(rwsem30));
}
EXPORT_SYMBOL(hi30_down_write);

void hi30_up_write(void *rwsem30)
{
	up_write(hi30_rwsem_get(rwsem30));
}
EXPORT_SYMBOL(hi30_up_write);

/* ---- work items ------------------------------------------------------- */

struct hi30_work {
	struct list_head node;
	struct work_struct *work;
	work_func_t fn;
};

static LIST_HEAD(hi30_works);

static void hi30_work_tramp(struct work_struct *work)
{
	struct hi30_work *h;
	work_func_t fn = NULL;
	unsigned long flags;

	spin_lock_irqsave(&hi30_spin, flags);
	list_for_each_entry(h, &hi30_works, node)
		if (h->work == work)
			fn = h->fn;
	spin_unlock_irqrestore(&hi30_spin, flags);
	HI30_ENTER();
	if (fn)
		fn(work);
}

/* Called by cv100_shim.c's schedule_work(): 3.0's INIT_WORK data, and a
 * trampoline so the work runs with a 3.0 thread_info. */
void hi30_work_prepare(struct work_struct *work)
{
	struct hi30_work *h;
	unsigned long flags;

	atomic_long_cmpxchg(&work->data, WORK30_INIT_DATA, WORK_STRUCT_NO_POOL);
	if (work->func == hi30_work_tramp)
		return;
	spin_lock_irqsave(&hi30_spin, flags);
	list_for_each_entry(h, &hi30_works, node)
		if (h->work == work)
			goto found;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (!h) {
		spin_unlock_irqrestore(&hi30_spin, flags);
		return;		/* runs without the 3.0 thread_info */
	}
	h->work = work;
	list_add(&h->node, &hi30_works);
found:
	h->fn = work->func;
	work->func = hi30_work_tramp;
	spin_unlock_irqrestore(&hi30_spin, flags);
}

/* ---- IRQs ------------------------------------------------------------- */

struct hi30_irq {
	struct list_head node;
	unsigned int hwirq, virq;
	void *dev;
	irq_handler_t handler, thread_fn;
};

static LIST_HEAD(hi30_irqs);

static irqreturn_t hi30_irq_tramp(int virq, void *arg)
{
	struct hi30_irq *h = arg;

	HI30_ENTER_IRQ();
	return h->handler(h->hwirq, h->dev);
}

static irqreturn_t hi30_irq_thread_tramp(int virq, void *arg)
{
	struct hi30_irq *h = arg;

	HI30_ENTER();
	return h->thread_fn(h->hwirq, h->dev);
}

static unsigned int hi30_map_irq(unsigned int hwirq)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL,
							 "arm,pl190-vic");
	struct irq_domain *d = np ? irq_find_host(np) : NULL;

	of_node_put(np);
	return d ? irq_create_mapping(d, hwirq) : 0;
}

int hi30_request_threaded_irq(unsigned int irq, irq_handler_t handler,
			      irq_handler_t thread_fn, unsigned long flags,
			      const char *name, void *dev)
{
	struct hi30_irq *h = kzalloc(sizeof(*h), GFP_KERNEL);
	int ret;

	if (!h)
		return -ENOMEM;
	h->hwirq = irq;
	h->virq = hi30_map_irq(irq);
	h->dev = dev;
	h->handler = handler;
	h->thread_fn = thread_fn;
	if (!h->virq) {
		kfree(h);
		return -EINVAL;
	}
	/* 3.0's IRQF_DISABLED (0x20) and friends are gone; keep trigger
	 * type, IRQF_SHARED and IRQF_ONESHOT */
	flags &= IRQF_TRIGGER_MASK | IRQF_SHARED | IRQF_ONESHOT;
	ret = request_threaded_irq(h->virq,
				   handler ? hi30_irq_tramp : NULL,
				   thread_fn ? hi30_irq_thread_tramp : NULL,
				   flags, name, h);
	if (ret) {
		kfree(h);
		return ret;
	}
	mutex_lock(&hi30_lock);
	list_add(&h->node, &hi30_irqs);
	mutex_unlock(&hi30_lock);
	return 0;
}
EXPORT_SYMBOL(hi30_request_threaded_irq);

void hi30_free_irq(unsigned int irq, void *dev)
{
	struct hi30_irq *h, *found = NULL;

	mutex_lock(&hi30_lock);
	list_for_each_entry(h, &hi30_irqs, node)
		if (h->hwirq == irq && h->dev == dev) {
			found = h;
			list_del(&h->node);
			break;
		}
	mutex_unlock(&hi30_lock);
	if (found) {
		free_irq(found->virq, found);
		kfree(found);
	}
}
EXPORT_SYMBOL(hi30_free_irq);

/* ---- module init ------------------------------------------------------ */

/*
 * HI30_BLOB_MODULES is " name name ", generated by hi3516cv100.kbuild from
 * the modules built out of kernel/obj/hi3516cv100/. Their init runs in the
 * insmod task right after MODULE_STATE_COMING.
 */
#ifndef HI30_BLOB_MODULES
#error "HI30_BLOB_MODULES must come from the family kbuild"
#endif

static bool hi30_is_blob(const struct module *mod)
{
	const char *list = HI30_BLOB_MODULES, *p;
	size_t n = strlen(mod->name);

	for (p = strstr(list, mod->name); p; p = strstr(p + 1, mod->name))
		if (p[-1] == ' ' && p[n] == ' ')
			return true;
	return false;
}

static int hi30_module_notify(struct notifier_block *nb, unsigned long state,
			      void *data)
{
	if (state == MODULE_STATE_COMING && hi30_is_blob(data))
		HI30_ENTER();
	return NOTIFY_DONE;
}

static struct notifier_block hi30_module_nb = {
	.notifier_call = hi30_module_notify,
};

int hi30_init(void)
{
	return register_module_notifier(&hi30_module_nb);
}

#endif /* >= 5.0 */
