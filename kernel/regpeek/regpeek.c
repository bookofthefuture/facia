/*
 * regpeek: read-only view of SoC registers for debugging (gt-display).
 * /proc/regpeek prints the audio codec's main registers (0x02030000) and the GPIO bank C/D
 * configuration and data words (PC11 codec power, PD20 speaker amp enable).
 * Writing "ADDR" (hex, physical) to /proc/regpeek adds that word to the printout.
 * Writing "ADDR VALUE" (both hex) writes VALUE there: only allowed inside the audio codec
 * (0x02030000-0x0203034c), for experiments on its analog settings.
 */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

static const struct { unsigned long addr; const char *name; } regs[] = {
	{ 0x02030000, "codec DAC_DPC" }, { 0x02030004, "codec DAC_VOL_CTRL" },
	{ 0x02030010, "codec DAC_FIFOC" }, { 0x02030014, "codec DAC_FIFOS" },
	{ 0x02030028, "codec DAC_DG" }, { 0x02030300, "codec ADC1_REG" },
	{ 0x02030310, "codec DAC_REG" }, { 0x02030318, "codec MICBIAS_REG" },
	{ 0x0203031c, "codec RAMP_REG" }, { 0x02030320, "codec BIAS_REG" },
	{ 0x02030348, "codec POWER_REG" }, { 0x020302c0, "codec AC_VERSION" },
	{ 0x02000064, "PC cfg1 (PC8-15)" }, { 0x02000070, "PC data" },
	{ 0x02000098, "PD cfg2 (PD16-23)" }, { 0x020000a0, "PD data" },
};
static unsigned long extra[8];
static int nextra;

static void show(struct seq_file *s, unsigned long a, const char *n)
{
	void __iomem *p = ioremap(a & ~3UL, 4);
	if (!p) {
		seq_printf(s, "%08lx %-20s map failed\n", a, n);
		return;
	}
	seq_printf(s, "%08lx %-20s %08x\n", a, n, readl(p));
	iounmap(p);
}

static int rp_show(struct seq_file *s, void *v)
{
	int i;
	for (i = 0; i < ARRAY_SIZE(regs); i++)
		show(s, regs[i].addr, regs[i].name);
	for (i = 0; i < nextra; i++)
		show(s, extra[i], "extra");
	return 0;
}

/* /proc/regpeek_all: every codec word 0x000-0x34c (skipping the FIFO data ports, whose reads
 * have side effects) and the CCU's audio clock registers, for a stock/ours comparison. */
static const struct { unsigned long addr; const char *name; } ccu[] = {
	{ 0x02001078, "CCU PLL_AUDIO" }, { 0x02001178, "CCU PLL_AUDIO_PAT0" },
	{ 0x0200117c, "CCU PLL_AUDIO_PAT1" }, { 0x02001a50, "CCU CODEC_DAC_CLK" },
	{ 0x02001a54, "CCU CODEC_ADC_CLK" }, { 0x02001a5c, "CCU CODEC_BGR" },
};

static int rpa_show(struct seq_file *s, void *v)
{
	void __iomem *p = ioremap(0x02030000, 0x350);
	unsigned int off;
	int i;
	if (!p)
		return -ENOMEM;
	for (off = 0; off <= 0x34c; off += 4) {
		if (off == 0x20 || off == 0x40)
			continue;
		seq_printf(s, "codec+%03x %08x\n", off, readl(p + off));
	}
	iounmap(p);
	for (i = 0; i < ARRAY_SIZE(ccu); i++)
		show(s, ccu[i].addr, ccu[i].name);
	return 0;
}

static int rpa_open(struct inode *i, struct file *f)
{
	return single_open_size(f, rpa_show, NULL, 16384);
}

static const struct file_operations rpa_fops = {
	.open = rpa_open, .read = seq_read, .llseek = seq_lseek, .release = single_release,
};

static ssize_t rp_write(struct file *f, const char __user *b, size_t n, loff_t *o)
{
	char buf[24];
	unsigned long a;
	if (n >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, b, n))
		return -EFAULT;
	buf[n] = 0;
	{
		unsigned long v;
		if (sscanf(buf, "%lx %lx", &a, &v) == 2) {
			void __iomem *p;
			if (a < 0x02030000 || a > 0x0203034c || (a & 3))
				return -EPERM;
			p = ioremap(a, 4);
			if (!p)
				return -ENOMEM;
			writel(v, p);
			iounmap(p);
			return n;
		}
	}
	if (kstrtoul(strim(buf), 16, &a) || nextra >= ARRAY_SIZE(extra))
		return -EINVAL;
	extra[nextra++] = a;
	return n;
}

static int rp_open(struct inode *i, struct file *f) { return single_open(f, rp_show, NULL); }
static const struct file_operations fops = {
	.open = rp_open, .read = seq_read, .write = rp_write, .llseek = seq_lseek, .release = single_release,
};

static int __init rp_init(void)
{
	if (!proc_create("regpeek", 0644, NULL, &fops))
		return -ENOMEM;
	if (!proc_create("regpeek_all", 0444, NULL, &rpa_fops)) {
		remove_proc_entry("regpeek", NULL);
		return -ENOMEM;
	}
	return 0;
}
static void __exit rp_exit(void)
{
	remove_proc_entry("regpeek_all", NULL);
	remove_proc_entry("regpeek", NULL);
}
module_init(rp_init);
module_exit(rp_exit);
MODULE_LICENSE("GPL");
