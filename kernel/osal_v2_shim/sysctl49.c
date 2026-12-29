// SPDX-License-Identifier: GPL-2.0
/*
 * sysctl49.c -- register a vendor blob's sysctl tables on a newer kernel.
 *
 * Blobs built against Linux 3.18 (hi3519v101) and 4.9 (hi3516cv200) hand the
 * kernel a tree of struct ctl_table linked through .child. Linux 6.6 dropped
 * the calls that took it and the member itself, so the entries also have
 * another size. The two old layouts are the same; one walker serves both.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysctl.h>
#include <linux/types.h>
#include <linux/version.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)

#include "abi49.h"

#define AT(base, off)		((void *)((char *)(base) + (off)))
#define PTR49(base, off)	(*(void **)AT(base, off))
#define U32_49(base, off)	(*(u32 *)AT(base, off))

/* 3.18's and 4.9's struct ctl_table: 36 bytes, with .child; 7.0's: 32, without. */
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

#endif /* >= 6.11: register_sysctl_sz() */
