/*
 * physdump: expose the ISP600's current parameter ("load") buffer as /proc/physdump (read-only), for
 * capturing it on a kernel without /dev/mem.  insmod physdump.ko
 *
 * The ISP sits behind the IOMMU, so its load-address register (0x05900024, stored >> 2) holds an IO virtual
 * address, not a physical one. Each page is translated with the ISP device's IOMMU domain, then read through
 * the kernel's linear map. 0x7700 bytes (ISP_LOAD_DRAM_SIZE).
 *
 * gt-display debugging aid. Built against our tree it also loads on the stock kernel (same vermagic), but
 * there module parameters are not applied (seen 2026-12-20), so it takes no parameters.
 */
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/iommu.h>
#include <linux/platform_device.h>

#define ISP_LOAD_ADDR_REG	0x05900024
#define ISP_DEV_NAME		"5900000.isp"
#define LOAD_SIZE		0x7700

static struct iommu_domain *domain;
static dma_addr_t iova;

static ssize_t physdump_read(struct file *f, char __user *buf, size_t len, loff_t *off)
{
	size_t done = 0;

	while (done < len && *off < LOAD_SIZE) {
		dma_addr_t a = iova + *off;
		size_t n = min_t(size_t, PAGE_SIZE - (a & ~PAGE_MASK), LOAD_SIZE - *off);
		phys_addr_t p;

		n = min(n, len - done);
		p = iommu_iova_to_phys(domain, a);
		if (!p || !pfn_valid(__phys_to_pfn(p)))
			return done ? done : -EFAULT;
		if (copy_to_user(buf + done, phys_to_virt(p), n))
			return -EFAULT;
		done += n;
		*off += n;
	}
	return done;
}

static const struct file_operations physdump_fops = {
	.owner = THIS_MODULE,
	.read = physdump_read,
};

static int __init physdump_init(void)
{
	struct device *dev;
	void __iomem *r;

	dev = bus_find_device_by_name(&platform_bus_type, NULL, ISP_DEV_NAME);
	if (!dev) {
		pr_err("physdump: no %s device\n", ISP_DEV_NAME);
		return -ENODEV;
	}
	domain = iommu_get_domain_for_dev(dev);
	put_device(dev);
	if (!domain) {
		pr_err("physdump: %s has no IOMMU domain\n", ISP_DEV_NAME);
		return -ENODEV;
	}
	r = ioremap(ISP_LOAD_ADDR_REG, 4);
	if (!r)
		return -ENOMEM;
	iova = (dma_addr_t)readl(r) << 2;
	iounmap(r);
	if (!iommu_iova_to_phys(domain, iova)) {
		pr_err("physdump: iova 0x%llx is not mapped\n", (unsigned long long)iova);
		return -EINVAL;
	}
	if (!proc_create("physdump", 0400, NULL, &physdump_fops))
		return -ENOMEM;
	pr_info("physdump: /proc/physdump = ISP load buffer, iova 0x%llx (phys 0x%llx), 0x%x bytes\n",
		(unsigned long long)iova, (unsigned long long)iommu_iova_to_phys(domain, iova), LOAD_SIZE);
	return 0;
}

static void __exit physdump_exit(void)
{
	remove_proc_entry("physdump", NULL);
}

module_init(physdump_init);
module_exit(physdump_exit);
MODULE_LICENSE("GPL");
