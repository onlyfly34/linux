// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nuvoton NUC970/NUC977 (ARM926EJ-S) device tree platform
 *
 * Forward-ported from arch/arm/mach-nuc970/ in Nuvoton's NUC970 Linux BSP
 * (Copyright (C) 2014 Nuvoton technology corporation). Everything except the
 * system reset and the ATEN board watchdog keep-alive lives in DT drivers.
 */

#include <linux/clk.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/printk.h>
#include <linux/reboot.h>
#include <linux/timer.h>

#include <asm/mach/arch.h>

/* GCR (system global control) registers */
#define GCR_AHBIPRST		0x060
#define GCR_MFP_BASE		0x070		/* MFP_GPA_L */
#define GCR_WRPRTR		0x1fc

static void __iomem *nuc970_gcr;

static void __iomem *nuc970_map_compatible(const char *compat)
{
	struct device_node *np;
	void __iomem *base;

	np = of_find_compatible_node(NULL, NULL, compat);
	if (!np)
		return NULL;
	base = of_iomap(np, 0);
	of_node_put(np);
	return base;
}

static void nuc970_restart(enum reboot_mode mode, const char *cmd)
{
	if (!nuc970_gcr)
		return;

	/* unlock the write-protected registers */
	while (readl(nuc970_gcr + GCR_WRPRTR) != 1) {
		writel(0x59, nuc970_gcr + GCR_WRPRTR);
		writel(0x16, nuc970_gcr + GCR_WRPRTR);
		writel(0x88, nuc970_gcr + GCR_WRPRTR);
	}
	writel(1, nuc970_gcr + GCR_AHBIPRST);	/* CHIPRST */
}

/*
 * ATEN PDU external hardware watchdog ("WDI") keep-alive.
 *
 * The ATEN boards have an external watchdog IC fed through a GPIO (PE4102:
 * PB12, legacy GPIO 44; PE8108: PI15, legacy GPIO 271). If the pin stops
 * toggling the IC hard-resets the board about 3 s into boot, long before
 * userland runs. Like the vendor kernel and our 5.10 port, hold the GPIO APB
 * clock on, put the pin in GPIO output mode and toggle it from a kernel
 * timer. A real lockup stops the timer, so the external watchdog still
 * catches hangs. The pin is driven directly (not through gpiolib) so that
 * userland can still export it if it wants to.
 *
 * A board may also name a pin to park low as early as possible (PE8108: the
 * buzzer on PG9, legacy GPIO 201, active high). It is driven directly too and
 * NOT claimed through gpiolib: the vendor buzzerd exports it later, and a
 * kernel claim would make that export fail and the box drop into burn-in
 * mode, buzzer on (seen on PE4102).
 */
#define GPIO_PORT_STRIDE	0x40		/* ports A..J */
#define GPIO_DIR		0x00
#define GPIO_DATAOUT		0x04
#define GCR_MFP(port, pin)	(GCR_MFP_BASE + (port) * 8 + ((pin) / 8) * 4)
#define WDI_PING_MS		100

struct nuc970_board_pins {
	const char *compatible;
	unsigned int wdi;		/* legacy GPIO number: port * 32 + pin */
	int park_low;			/* legacy GPIO number, or -1 */
};

static const struct nuc970_board_pins nuc970_boards[] __initconst = {
	{ "aten,pe4102", 1 * 32 + 12, -1 },		/* WDI PB12 */
	{ "aten,pe8108", 8 * 32 + 15, 6 * 32 + 9 },	/* WDI PI15, buzzer PG9 */
};

static void __iomem *nuc970_wdi_dout;
static u32 nuc970_wdi_bit;
static struct timer_list nuc970_wdi_timer;

static void nuc970_wdi_ping(struct timer_list *unused)
{
	writel(readl(nuc970_wdi_dout) ^ nuc970_wdi_bit, nuc970_wdi_dout);
	mod_timer(&nuc970_wdi_timer, jiffies + msecs_to_jiffies(WDI_PING_MS));
}

/* mux a legacy GPIO to the GPIO function and make it an output at @level */
static void __init nuc970_gpio_out(void __iomem *gpio, unsigned int nr,
				   int level)
{
	unsigned int port = nr / 32, pin = nr % 32;
	void __iomem *base = gpio + port * GPIO_PORT_STRIDE;
	u32 v;

	if (level >= 0) {
		v = readl(base + GPIO_DATAOUT);
		writel(level ? v | BIT(pin) : v & ~BIT(pin),
		       base + GPIO_DATAOUT);
	}
	v = readl(nuc970_gcr + GCR_MFP(port, pin));
	writel(v & ~(0xfu << ((pin % 8) * 4)), nuc970_gcr + GCR_MFP(port, pin));
	writel(readl(base + GPIO_DIR) | BIT(pin), base + GPIO_DIR);
}

static int __init nuc970_wdi_init(void)
{
	const struct nuc970_board_pins *b = NULL;
	struct device_node *np;
	void __iomem *gpio;
	struct clk *clk;
	int i;

	for (i = 0; i < ARRAY_SIZE(nuc970_boards); i++)
		if (of_machine_is_compatible(nuc970_boards[i].compatible))
			b = &nuc970_boards[i];
	if (!b) {
		pr_info("nuc970 wdi: no external watchdog pin known for this board\n");
		return 0;
	}

	np = of_find_compatible_node(NULL, NULL, "nuvoton,nuc970-gpio");
	if (!np) {
		pr_err("nuc970 wdi: no GPIO node\n");
		return -ENODEV;
	}
	gpio = of_iomap(np, 0);
	/* keep the GPIO APB clock enabled for the lifetime of the system */
	clk = of_clk_get_by_name(np, "pclk");
	of_node_put(np);
	if (!gpio || !nuc970_gcr) {
		pr_err("nuc970 wdi: cannot map GPIO/GCR\n");
		return -ENOMEM;
	}
	if (IS_ERR(clk) || clk_prepare_enable(clk))
		pr_err("nuc970 wdi: cannot enable GPIO clock\n");

	if (b->park_low >= 0)
		nuc970_gpio_out(gpio, b->park_low, 0);

	/* the WDI keeps its current level; only the direction/mux are set */
	nuc970_gpio_out(gpio, b->wdi, -1);
	nuc970_wdi_dout = gpio + (b->wdi / 32) * GPIO_PORT_STRIDE + GPIO_DATAOUT;
	nuc970_wdi_bit = BIT(b->wdi % 32);

	pr_info("nuc970 wdi: feeding external watchdog on P%c%u every %d ms\n",
		'A' + b->wdi / 32, b->wdi % 32, WDI_PING_MS);
	timer_setup(&nuc970_wdi_timer, nuc970_wdi_ping, 0);
	mod_timer(&nuc970_wdi_timer, jiffies + msecs_to_jiffies(WDI_PING_MS));
	return 0;
}

static int __init nuc970_early_init(void)
{
	if (!of_machine_is_compatible("nuvoton,nuc970"))
		return 0;

	nuc970_gcr = nuc970_map_compatible("nuvoton,nuc970-gcr");
	if (!nuc970_gcr)
		pr_warn("nuc970: no GCR node, restart unavailable\n");

	return nuc970_wdi_init();
}
early_initcall(nuc970_early_init);

static const char *const nuc970_dt_compat[] __initconst = {
	"nuvoton,nuc970",
	NULL
};

DT_MACHINE_START(NUC970_DT, "Nuvoton NUC970 (Device Tree)")
	.dt_compat	= nuc970_dt_compat,
	.restart	= nuc970_restart,
MACHINE_END
