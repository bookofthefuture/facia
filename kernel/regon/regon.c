/*
 * regon: claim and enable regulators by name, for experiments (gt-display).
 *   insmod regon.ko names=pmc-aldo,pmc-ldoa
 * Holds them enabled until the module is removed.
 */
#include <linux/module.h>
#include <linux/regulator/consumer.h>

static char *names[8];
static int count;
module_param_array(names, charp, &count, 0444);
static struct regulator *regs[8];

static int __init regon_init(void)
{
	int i;
	for (i = 0; i < count; i++) {
		struct regulator *r = regulator_get(NULL, names[i]);
		if (IS_ERR(r)) {
			pr_info("regon: %s: get failed %ld\n", names[i], PTR_ERR(r));
			continue;
		}
		pr_info("regon: %s was %s, %d uV\n", names[i], regulator_is_enabled(r) ? "on" : "off",
			regulator_get_voltage(r));
		if (regulator_enable(r))
			pr_info("regon: %s: enable failed\n", names[i]);
		else
			pr_info("regon: %s now %s\n", names[i], regulator_is_enabled(r) ? "on" : "off");
		regs[i] = r;
	}
	return 0;
}

static void __exit regon_exit(void)
{
	int i;
	for (i = 0; i < count; i++)
		if (regs[i]) {
			regulator_disable(regs[i]);
			regulator_put(regs[i]);
		}
}
module_init(regon_init);
module_exit(regon_exit);
MODULE_LICENSE("GPL");
