// SPDX-License-Identifier: GPL-2.0
/* lowblock: can Linux hand out a block at a fixed physical address (a second region of XNU's RAM)? Loads, tries each base, keeps the first. */
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/gfp.h>
#include <linux/mm.h>

static unsigned long bases[8] = { 0xe0000000, 0xd8000000, 0xe8000000 };
static int nbases = 3, mb = 384;
module_param_array(bases, ulong, &nbases, 0444);
module_param(mb, int, 0444);

static int (*alloc_range)(unsigned long, unsigned long, acr_flags_t, gfp_t);
static unsigned long held;

static int __init lowblock_init(void)
{
	struct kprobe kp = { .symbol_name = "kallsyms_lookup_name" };
	unsigned long (*lookup)(const char *), n = (unsigned long)mb << (20 - PAGE_SHIFT);

	if (register_kprobe(&kp))
		return -ENOENT;
	lookup = (void *)kp.addr;
	unregister_kprobe(&kp);
	alloc_range = (void *)lookup("alloc_contig_range_noprof");
	if (!alloc_range)
		return -ENOENT;
	for (int i = 0; i < nbases; i++) {
		unsigned long pfn = PHYS_PFN(bases[i]);
		int err = alloc_range(pfn, pfn + n, ACR_FLAGS_NONE, GFP_KERNEL);

		pr_info("lowblock: %d MB at %#lx: %d\n", mb, bases[i], err);
		if (!err) {
			held = pfn;
			return 0;
		}
	}
	return -ENOMEM;
}

static void __exit lowblock_exit(void)
{
	if (held)
		free_contig_range(held, (unsigned long)mb << (20 - PAGE_SHIFT));
}

module_init(lowblock_init);
module_exit(lowblock_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("hold a block of RAM at a fixed address");
