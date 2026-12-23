/*
 * iovastat: how much of the shared IOMMU address space (ARM dma-iommu mapping, one for every
 * sunxi master) is in use. /proc/iovastat: bitmaps in use, then pages allocated in each and the
 * largest free run. For chasing the display's "dma_map_sg failed" after minutes of video.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/bitmap.h>
#include <asm/dma-iommu.h>

static struct device *dev;

static int show(struct seq_file *m, void *v)
{
	struct dma_iommu_mapping *map = to_dma_iommu_mapping(dev);
	unsigned long flags;
	int i;

	if (!map) {
		seq_puts(m, "no mapping\n");
		return 0;
	}
	spin_lock_irqsave(&map->lock, flags);
	seq_printf(m, "base %08x bitmaps %u of %u, %u pages each\n", (unsigned)map->base, map->nr_bitmaps,
		   map->extensions, map->bits);
	for (i = 0; i < map->nr_bitmaps; i++) {
		unsigned long *b = map->bitmaps[i];
		unsigned int used = bitmap_weight(b, map->bits), run = 0, best = 0, bit;
		for (bit = 0; bit < map->bits; bit++) {
			if (test_bit(bit, b)) {
				run = 0;
			} else if (++run > best) {
				best = run;
			}
		}
		seq_printf(m, "%2d: used %6u pages, largest free run %6u pages\n", i, used, best);
	}
	spin_unlock_irqrestore(&map->lock, flags);
	return 0;
}

static int open_(struct inode *i, struct file *f)
{
	return single_open(f, show, NULL);
}

static const struct file_operations fops = {
	.open = open_,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init iovastat_init(void)
{
	dev = bus_find_device_by_name(&platform_bus_type, NULL, "5000000.disp");
	if (!dev)
		return -ENODEV;
	proc_create("iovastat", 0444, NULL, &fops);
	return 0;
}

static void __exit iovastat_exit(void)
{
	remove_proc_entry("iovastat", NULL);
	put_device(dev);
}

module_init(iovastat_init);
module_exit(iovastat_exit);
MODULE_LICENSE("GPL");
