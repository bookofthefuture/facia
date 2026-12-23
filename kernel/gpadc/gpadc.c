/*
 * gpadc: the SoC's general-purpose ADC (0x02009000, 12 bits over 0-1.8 V) for gt-display.
 * Our kernel leaves it off (the device-tree node is disabled). Loading this module switches it
 * on in continuous mode on all eight channels; /proc/gpadc prints each channel's raw value and
 * millivolts at the pin.
 *
 * Supply monitoring: channel vin_ch (default 0, the board's "ADC" pad) is sampled 100 times a
 * second. /proc/vin prints "NOW MIN MAX" in millivolts at the pin, MIN and MAX since the last
 * "reset" written to it (facia-up's heartbeat resets it each minute), so a short dip shows. Scaling
 * to the supply (the divider on the pad) is done in user space (car.conf vin_ratio).
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#define GP_SR_REG 0x00
#define GP_CTRL_REG 0x04
#define GP_CS_EN_REG 0x08
#define GP_CH_DATA(n) (0x80 + 4 * (n))
#define GP_ADC_EN (1 << 16)
#define GP_CALI_EN (1 << 17)
#define GP_MODE_CONTINUOUS (2 << 18)	/* the SDK header's comment says bits 8-9: wrong */

static void __iomem *base;
static struct clk *clk;
static int vin_ch;
module_param(vin_ch, int, 0444);
static struct timer_list vin_timer;
static DEFINE_SPINLOCK(vin_lock);
static u32 vin_now, vin_min = 0xffff, vin_max;

static void vin_sample(unsigned long d)
{
	u32 mv = (readl(base + GP_CH_DATA(vin_ch)) & 0xfff) * 1800 / 4095;
	unsigned long fl;
	spin_lock_irqsave(&vin_lock, fl);
	vin_now = mv;
	if (mv < vin_min)
		vin_min = mv;
	if (mv > vin_max)
		vin_max = mv;
	spin_unlock_irqrestore(&vin_lock, fl);
	mod_timer(&vin_timer, jiffies + max(1, HZ / 100));
}

static int vin_show(struct seq_file *s, void *v)
{
	unsigned long fl;
	u32 n, lo, hi;
	spin_lock_irqsave(&vin_lock, fl);
	n = vin_now, lo = vin_min, hi = vin_max;
	spin_unlock_irqrestore(&vin_lock, fl);
	seq_printf(s, "%u %u %u\n", n, lo == 0xffff ? n : lo, hi);
	return 0;
}

static int vin_open(struct inode *i, struct file *f)
{
	return single_open(f, vin_show, NULL);
}

static ssize_t vin_write(struct file *f, const char __user *buf, size_t n, loff_t *pos)
{
	unsigned long fl;
	spin_lock_irqsave(&vin_lock, fl);
	vin_min = 0xffff;
	vin_max = 0;
	spin_unlock_irqrestore(&vin_lock, fl);
	return n;
}

static const struct file_operations vin_fops = {
	.open = vin_open, .read = seq_read, .write = vin_write, .llseek = seq_lseek,
	.release = single_release,
};

static int gp_show(struct seq_file *s, void *v)
{
	int i;
	for (i = 0; i < 0x40; i += 4)
		seq_printf(s, "reg %02x %08x\n", i, readl(base + i));
	for (i = 0; i < 8; i++) {
		u32 raw = readl(base + GP_CH_DATA(i)) & 0xfff;
		seq_printf(s, "ch%d %4u %4u mV\n", i, raw, raw * 1800 / 4095);
	}
	return 0;
}

static int gp_open(struct inode *i, struct file *f)
{
	return single_open(f, gp_show, NULL);
}

/* "OFFSET VALUE" (hex) writes a GPADC register: for experiments. */
static ssize_t gp_write(struct file *f, const char __user *buf, size_t n, loff_t *pos)
{
	char k[32];
	unsigned int off, val;
	if (n >= sizeof(k))
		return -EINVAL;
	if (copy_from_user(k, buf, n))
		return -EFAULT;
	k[n] = 0;
	if (sscanf(k, "%x %x", &off, &val) != 2 || off >= 0x400 || (off & 3))
		return -EINVAL;
	writel(val, base + off);
	return n;
}

static const struct file_operations gp_fops = {
	.open = gp_open, .read = seq_read, .write = gp_write, .llseek = seq_lseek,
	.release = single_release,
};

static int __init gp_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "allwinner,sunxi-gpadc");
	if (!np)
		return -ENODEV;
	clk = of_clk_get(np, 0);
	of_node_put(np);
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	if (clk_prepare_enable(clk)) {
		clk_put(clk);
		return -EIO;
	}
	base = ioremap(0x02009000, 0x400);
	if (!base) {
		clk_disable_unprepare(clk);
		clk_put(clk);
		return -ENOMEM;
	}
	writel((24000000 / 1000 - 1) << 16, base + GP_SR_REG);	/* 1 kHz */
	writel(0xff, base + GP_CS_EN_REG);			/* channels 0-7 */
	writel(GP_CALI_EN, base + GP_CTRL_REG);			/* calibrate */
	msleep(10);
	writel(GP_ADC_EN | GP_MODE_CONTINUOUS, base + GP_CTRL_REG);
	proc_create("gpadc", 0644, NULL, &gp_fops);
	if (vin_ch < 0 || vin_ch > 3)
		vin_ch = 0;
	proc_create("vin", 0644, NULL, &vin_fops);
	setup_timer(&vin_timer, vin_sample, 0);
	mod_timer(&vin_timer, jiffies + HZ / 10);
	return 0;
}

static void __exit gp_exit(void)
{
	del_timer_sync(&vin_timer);
	remove_proc_entry("vin", NULL);
	remove_proc_entry("gpadc", NULL);
	writel(0, base + GP_CTRL_REG);
	iounmap(base);
	clk_disable_unprepare(clk);
	clk_put(clk);
}

module_init(gp_init);
module_exit(gp_exit);
MODULE_LICENSE("GPL");
