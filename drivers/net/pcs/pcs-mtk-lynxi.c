// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2018-2019 MediaTek Inc.
/* A library and platform driver for the MediaTek LynxI SGMII circuit
 *
 * Author: Sean Wang <sean.wang@mediatek.com>
 * Author: Alexander Couzens <lynxis@fe80.eu>
 * Author: Daniel Golle <daniel@makrotopia.org>
 *
 */

#include <linux/clk.h>
#include <linux/mdio.h>
#include <linux/mfd/syscon.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/pcs/pcs-mtk-lynxi.h>
#include <linux/phy/phy.h>
#include <linux/phylink.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/reset.h>

/* SGMII subsystem config registers */
/* BMCR (low 16) BMSR (high 16) */
#define SGMSYS_PCS_CONTROL_1		0x0
#define SGMII_BMCR			GENMASK(15, 0)
#define SGMII_BMSR			GENMASK(31, 16)
#define SGMII_LINK_STATUS		BIT(18)
#define SGMII_REF_CK_SEL		BIT(24)

#define SGMSYS_PCS_DEVICE_ID		0x4
#define SGMII_LYNXI_DEV_ID		0x4d544950

#define SGMSYS_PCS_ADVERTISE		0x8
#define SGMII_ADVERTISE			GENMASK(15, 0)
#define SGMII_LPA			GENMASK(31, 16)

#define SGMSYS_PCS_SCRATCH		0x14
#define SGMII_DEV_VERSION		GENMASK(31, 16)

/* Register to programmable link timer, the unit in 2 * 8ns */
#define SGMSYS_PCS_LINK_TIMER		0x18
#define SGMII_LINK_TIMER_MASK		GENMASK(19, 0)
#define SGMII_LINK_TIMER_VAL(ns)	FIELD_PREP(SGMII_LINK_TIMER_MASK, \
						   ((ns) / 2 / 8))

/* Register to control remote fault */
#define SGMSYS_SGMII_MODE		0x20
#define SGMII_IF_MODE_SGMII		BIT(0)
#define SGMII_SPEED_DUPLEX_AN		BIT(1)
#define SGMII_SPEED_MASK		GENMASK(3, 2)
#define SGMII_SPEED_10			FIELD_PREP(SGMII_SPEED_MASK, 0)
#define SGMII_SPEED_100			FIELD_PREP(SGMII_SPEED_MASK, 1)
#define SGMII_SPEED_1000		FIELD_PREP(SGMII_SPEED_MASK, 2)
#define SGMII_DUPLEX_HALF		BIT(4)
#define SGMII_REMOTE_FAULT_DIS		BIT(8)
#define SGMII_TRXBUF_THR_MASK		GENMASK(31, 16)
#define SGMII_TRXBUF_THR(x)		FIELD_PREP(SGMII_TRXBUF_THR_MASK, (x))

/* Register to reset SGMII design */
#define SGMSYS_RESERVED_0		0x34
#define SGMII_SW_RESET			BIT(0)

/* Register to set SGMII speed, ANA RG_ Control Signals III */
#define SGMII_PHY_SPEED_MASK		GENMASK(3, 2)
#define SGMII_PHY_SPEED_1_25G		FIELD_PREP(SGMII_PHY_SPEED_MASK, 0)
#define SGMII_PHY_SPEED_3_125G		FIELD_PREP(SGMII_PHY_SPEED_MASK, 1)

/* Register to power up QPHY */
#define SGMSYS_QPHY_PWR_STATE_CTRL	0xe8
#define	SGMII_PHYA_PWD			(BIT(4) | BIT(3) | BIT(0))

/* Register to QPHY wrapper control */
#define SGMSYS_QPHY_WRAP_CTRL		0xec
#define SGMII_PN_SWAP_MASK		GENMASK(1, 0)
#define SGMII_PN_SWAP_RX		BIT(1)
#define SGMII_PN_SWAP_TX		BIT(0)

#define MTK_NETSYS_V3_AMA_RGC3		0x128

static LIST_HEAD(mtk_pcs_lynxi_instances);
static DEFINE_MUTEX(instance_mutex);

static int mtk_pcs_lynxi_config(struct phylink_pcs *pcs, unsigned int neg_mode,
				phy_interface_t interface,
				const unsigned long *advertising,
				bool permit_pause_to_mac);

struct mtk_pcs_lynxi *pcs_to_mtk_pcs_lynxi(struct phylink_pcs *pcs)
{
	return container_of(pcs, struct mtk_pcs_lynxi, pcs);
}

static unsigned int mtk_pcs_lynxi_inband_caps(struct phylink_pcs *pcs,
					      phy_interface_t interface)
{
	switch (interface) {
	case PHY_INTERFACE_MODE_1000BASEX:
	case PHY_INTERFACE_MODE_2500BASEX:
	case PHY_INTERFACE_MODE_SGMII:
	case PHY_INTERFACE_MODE_QSGMII:
		return LINK_INBAND_DISABLE | LINK_INBAND_ENABLE;

	default:
		return 0;
	}
}

static int mtk_pcs_lynxi_link_status(struct mtk_pcs_lynxi *mpcs)
{
	unsigned int val;

	mutex_lock(&mpcs->regmap_lock);
	regmap_read(mpcs->regmap, SGMSYS_PCS_CONTROL_1, &val);
	mutex_unlock(&mpcs->regmap_lock);

	return FIELD_GET(SGMII_LINK_STATUS, val);
}

static void mtk_pcs_lynxi_store_mpcs_state(struct mtk_pcs_lynxi *mpcs,
					   const struct phylink_link_state *state)
{
	mpcs->state.speed = state->speed;
	mpcs->state.duplex = state->duplex;
	mpcs->state.interface = state->interface;
	mpcs->state.an_complete = state->an_complete;

	/* Publish the link flag last, so that a concurrent
	 * mtk_pcs_lynxi_load_mpcs_state() seeing the link as up also sees the
	 * speed, duplex and an_complete that belong to it.
	 */
	smp_wmb();
	mpcs->state.link = state->link;
}

static void mtk_pcs_lynxi_load_mpcs_state(struct mtk_pcs_lynxi *mpcs,
					  struct phylink_link_state *state)
{
	/* When the interface of the mpcs is not initialized,
	 * we should not report the states.
	 */
	if (mpcs->state.interface == PHY_INTERFACE_MODE_NA) {
		state->link = false;
		return;
	}

	state->link = mpcs->state.link;

	/* Pair with the smp_wmb() in mtk_pcs_lynxi_store_mpcs_state(): once
	 * the link flag has been read, the speed, duplex and an_complete that
	 * belong to it are visible as well.
	 */
	smp_rmb();
	state->speed = mpcs->state.speed;
	state->duplex = mpcs->state.duplex;
	state->interface = mpcs->state.interface;
	state->an_complete = mpcs->state.an_complete;
}

static void mtk_pcs_lynxi_update_state(struct mtk_pcs_lynxi *mpcs)
{
	struct phylink_link_state state = mpcs->state;
	unsigned int bm, adv;

	/* An empty advertisement means mtk_pcs_lynxi_get_state() has not run
	 * yet. Decoding now would report the link as up with speed 0.
	 */
	if (linkmode_empty(state.advertising))
		return;

	mutex_lock(&mpcs->regmap_lock);

	/* Read the BMSR and LPA */
	if (regmap_read(mpcs->regmap, SGMSYS_PCS_CONTROL_1, &bm) ||
	    regmap_read(mpcs->regmap, SGMSYS_PCS_ADVERTISE, &adv)) {
		state.link = false;
		return;
	}

	phylink_mii_c22_pcs_decode_state(&state, mpcs->neg_mode,
					 FIELD_GET(SGMII_BMSR, bm),
					 FIELD_GET(SGMII_LPA, adv));

	state.interface = mpcs->interface;

	mutex_unlock(&mpcs->regmap_lock);

	mtk_pcs_lynxi_store_mpcs_state(mpcs, &state);
}

static void mtk_pcs_lynxi_get_state(struct phylink_pcs *pcs,
				    unsigned int neg_mode,
				    struct phylink_link_state *state)
{
	struct mtk_pcs_lynxi *mpcs = pcs_to_mtk_pcs_lynxi(pcs);

	/* Passing the advertising and lp_advertising parameters to
	 * phylink_mii_c22_pcs_decode_state()in mtk_pcs_lynxi_update_state().
	 */
	linkmode_copy(mpcs->state.advertising, state->advertising);
	linkmode_copy(mpcs->state.lp_advertising, state->lp_advertising);

	mtk_pcs_lynxi_load_mpcs_state(mpcs, state);
}

static void mtk_pcs_lynxi_hw_reset(struct mtk_pcs_lynxi *mpcs)
{
	if (!mpcs->rstc)
		return;

	reset_control_assert(mpcs->rstc);
	udelay(100);
	reset_control_deassert(mpcs->rstc);
	mdelay(1);
}

static int mtk_pcs_lynxi_config(struct phylink_pcs *pcs, unsigned int neg_mode,
				phy_interface_t interface,
				const unsigned long *advertising,
				bool permit_pause_to_mac)
{
	struct mtk_pcs_lynxi *mpcs = pcs_to_mtk_pcs_lynxi(pcs);
	bool mode_changed = false, changed;
	unsigned int rgc3, sgm_mode, bmcr = 0, trxbuf_thr = 0x3112;
	unsigned int pnswap_tx, pnswap_rx;
	int advertise, link_timer;

	advertise = phylink_mii_c22_pcs_encode_advertisement(interface,
							     advertising);
	if (advertise < 0)
		return advertise;

	/* Clearing IF_MODE_BIT0 switches the PCS to BASE-X mode, and
	 * we assume that fixes it's speed at bitrate = line rate (in
	 * other words, 1000Mbps or 2500Mbps).
	 */
	if (interface == PHY_INTERFACE_MODE_SGMII)
		sgm_mode = SGMII_IF_MODE_SGMII;
	else
		sgm_mode = 0;

	if (neg_mode & PHYLINK_PCS_NEG_INBAND)
		sgm_mode |= SGMII_REMOTE_FAULT_DIS;

	if (neg_mode == PHYLINK_PCS_NEG_INBAND_ENABLED) {
		if (interface != PHY_INTERFACE_MODE_2500BASEX) {
			sgm_mode |= SGMII_SPEED_DUPLEX_AN;
			bmcr = BMCR_ANENABLE;
		}
	}

	/* Configure SGMII PCS clock source */
	if (mpcs->flags & MTK_SGMII_FLAG_PHYA_TRX_CK) {
		bmcr |= SGMII_REF_CK_SEL;
		trxbuf_thr = 0x2111;
	}

	link_timer = phylink_get_link_timer_ns(interface);
	if (link_timer < 0)
		return link_timer;

	mutex_lock(&mpcs->regmap_lock);

	if (mpcs->interface != interface || mpcs->neg_mode != neg_mode) {
		mpcs->interface = interface;
		mpcs->neg_mode = neg_mode;
		mode_changed = true;
	}

	/* PHYA power down */
	regmap_set_bits(mpcs->regmap, SGMSYS_QPHY_PWR_STATE_CTRL,
			SGMII_PHYA_PWD);

	/* Reset SGMII PCS state */
	if (mpcs->xfi_tphy)
		phy_reset(mpcs->xfi_tphy);

	mtk_pcs_lynxi_hw_reset(mpcs);
	regmap_set_bits(mpcs->regmap, SGMSYS_RESERVED_0,
			SGMII_SW_RESET);

	/* Configure the interface polarity */
	pnswap_tx = (mpcs->flags & MTK_SGMII_FLAG_PN_SWAP_TX) ?
		    SGMII_PN_SWAP_TX : 0;
	pnswap_rx = (mpcs->flags & MTK_SGMII_FLAG_PN_SWAP_RX) ?
		    SGMII_PN_SWAP_RX : 0;
	regmap_update_bits(mpcs->regmap, SGMSYS_QPHY_WRAP_CTRL,
			   SGMII_PN_SWAP_MASK,
			   pnswap_tx | pnswap_rx);

	if (interface == PHY_INTERFACE_MODE_2500BASEX)
		rgc3 = SGMII_PHY_SPEED_3_125G;
	else
		rgc3 = SGMII_PHY_SPEED_1_25G;

	/* Configure the underlying interface speed */
	regmap_update_bits(mpcs->regmap, mpcs->ana_rgc3,
			   SGMII_PHY_SPEED_MASK, rgc3);

	/* Setup the link timer */
	regmap_write(mpcs->regmap, SGMSYS_PCS_LINK_TIMER,
		     SGMII_LINK_TIMER_VAL(link_timer));

	/* Update the advertisement, noting whether it has changed */
	regmap_update_bits_check(mpcs->regmap, SGMSYS_PCS_ADVERTISE,
				 SGMII_ADVERTISE, advertise, &changed);
	/* Save the advertisement when the advertising pointer does not
	 * come from link_poll.
	 */
	if (changed && advertising != mpcs->advertising)
		linkmode_copy(mpcs->advertising, advertising);

	/* Update the sgmsys mode register */
	regmap_update_bits(mpcs->regmap, SGMSYS_SGMII_MODE,
			   SGMII_TRXBUF_THR_MASK |
			   SGMII_REMOTE_FAULT_DIS | SGMII_DUPLEX_HALF |
			   SGMII_SPEED_DUPLEX_AN | SGMII_IF_MODE_SGMII,
			   SGMII_TRXBUF_THR(trxbuf_thr) | sgm_mode);

	/* Update the BMCR */
	regmap_update_bits(mpcs->regmap, SGMSYS_PCS_CONTROL_1,
			   SGMII_REF_CK_SEL | BMCR_ANENABLE, bmcr);

	/* Release PHYA power down state
	 * Only removing bit SGMII_PHYA_PWD isn't enough.
	 * There are cases when the SGMII_PHYA_PWD register contains 0x9 which
	 * prevents SGMII from working. The SGMII still shows link but no traffic
	 * can flow. Writing 0x0 to the PHYA_PWD register fix the issue. 0x0 was
	 * taken from a good working state of the SGMII interface.
	 * Unknown how much the QPHY needs but it is racy without a sleep.
	 * Tested on mt7622 & mt7986.
	 */
	usleep_range(50, 100);
	regmap_write(mpcs->regmap, SGMSYS_QPHY_PWR_STATE_CTRL, 0);

	/* Setup PMA/PMD */
	phy_set_mode_ext(mpcs->xfi_tphy, PHY_MODE_ETHERNET, interface);

	mutex_unlock(&mpcs->regmap_lock);

	return changed || mode_changed;
}

static void mtk_pcs_lynxi_restart_an(struct phylink_pcs *pcs)
{
	struct mtk_pcs_lynxi *mpcs = pcs_to_mtk_pcs_lynxi(pcs);

	mutex_lock(&mpcs->regmap_lock);
	regmap_set_bits(mpcs->regmap, SGMSYS_PCS_CONTROL_1, BMCR_ANRESTART);
	mutex_unlock(&mpcs->regmap_lock);
}

static void mtk_pcs_lynxi_link_up(struct phylink_pcs *pcs,
				  unsigned int neg_mode,
				  phy_interface_t interface, int speed,
				  int duplex)
{
	struct mtk_pcs_lynxi *mpcs = pcs_to_mtk_pcs_lynxi(pcs);
	unsigned long t_start = jiffies;
	unsigned int sgm_mode;

	do {
		msleep(100);

		if (mtk_pcs_lynxi_link_status(mpcs))
			goto setup_force;

	} while (time_before(jiffies, t_start + msecs_to_jiffies(10000)));

	dev_warn(mpcs->dev, "wait link up timeout!\n");

setup_force:
	if (neg_mode != PHYLINK_PCS_NEG_INBAND_ENABLED) {
		/* Force the speed and duplex setting */
		if (speed == SPEED_10)
			sgm_mode = SGMII_SPEED_10;
		else if (speed == SPEED_100)
			sgm_mode = SGMII_SPEED_100;
		else
			sgm_mode = SGMII_SPEED_1000;

		if (duplex != DUPLEX_FULL)
			sgm_mode |= SGMII_DUPLEX_HALF;

		mutex_lock(&mpcs->regmap_lock);
		regmap_update_bits(mpcs->regmap, SGMSYS_SGMII_MODE,
				   SGMII_DUPLEX_HALF | SGMII_SPEED_MASK,
				   sgm_mode);
		mutex_unlock(&mpcs->regmap_lock);
	}
}

static void mtk_pcs_lynxi_link_poll(struct work_struct *work)
{
	struct mtk_pcs_lynxi *mpcs = container_of(work, struct mtk_pcs_lynxi,
						  link_poll.work);

	if ((mpcs->interface != PHY_INTERFACE_MODE_SGMII &&
	     mpcs->interface != PHY_INTERFACE_MODE_1000BASEX &&
	     mpcs->interface != PHY_INTERFACE_MODE_2500BASEX) ||
	    (mpcs->poll == false))
		goto exit;

	if (mtk_pcs_lynxi_link_status(mpcs)) {
		mtk_pcs_lynxi_update_state(mpcs);
	} else {
		mpcs->state.link = false;
		mtk_pcs_lynxi_config(&mpcs->pcs, mpcs->neg_mode, mpcs->interface,
				     mpcs->advertising, false);
	}

exit:
	if (!delayed_work_pending(&mpcs->link_poll))
		schedule_delayed_work(&mpcs->link_poll, msecs_to_jiffies(1000));
}

static int mtk_pcs_lynxi_enable(struct phylink_pcs *pcs)
{
	struct mtk_pcs_lynxi *mpcs = pcs_to_mtk_pcs_lynxi(pcs);

	if (mpcs->sgmii_tx && mpcs->sgmii_rx) {
		clk_prepare_enable(mpcs->sgmii_rx);
		clk_prepare_enable(mpcs->sgmii_tx);
	}

	if (mpcs->xfi_tphy)
		phy_power_on(mpcs->xfi_tphy);

	if (!delayed_work_pending(&mpcs->link_poll))
		schedule_delayed_work(&mpcs->link_poll, msecs_to_jiffies(1000));

	return 0;
}

static void mtk_pcs_lynxi_disable(struct phylink_pcs *pcs)
{
	struct mtk_pcs_lynxi *mpcs = pcs_to_mtk_pcs_lynxi(pcs);

	cancel_delayed_work_sync(&mpcs->link_poll);

	mpcs->state.link = false;

	regmap_set_bits(mpcs->regmap, SGMSYS_QPHY_PWR_STATE_CTRL, SGMII_PHYA_PWD);

	if (mpcs->sgmii_tx && mpcs->sgmii_rx) {
		clk_disable_unprepare(mpcs->sgmii_tx);
		clk_disable_unprepare(mpcs->sgmii_rx);
	}

	mpcs->interface = PHY_INTERFACE_MODE_NA;

	if (mpcs->xfi_tphy)
		phy_power_off(mpcs->xfi_tphy);
}

static const struct phylink_pcs_ops mtk_pcs_lynxi_ops = {
	.pcs_inband_caps = mtk_pcs_lynxi_inband_caps,
	.pcs_get_state = mtk_pcs_lynxi_get_state,
	.pcs_config = mtk_pcs_lynxi_config,
	.pcs_an_restart = mtk_pcs_lynxi_restart_an,
	.pcs_link_up = mtk_pcs_lynxi_link_up,
	.pcs_disable = mtk_pcs_lynxi_disable,
	.pcs_enable = mtk_pcs_lynxi_enable,
};

static struct phylink_pcs *mtk_pcs_lynxi_init(struct device *dev, struct regmap *regmap,
					      u32 ana_rgc3, u32 flags,
					      struct mtk_pcs_lynxi *prealloc)
{
	struct mtk_pcs_lynxi *mpcs;
	u32 id, ver;
	int ret;

	ret = regmap_read(regmap, SGMSYS_PCS_DEVICE_ID, &id);
	if (ret < 0)
		return ERR_PTR(ret);

	if (id != SGMII_LYNXI_DEV_ID) {
		dev_err(dev, "unknown PCS device id %08x\n", id);
		return ERR_PTR(-ENODEV);
	}

	ret = regmap_read(regmap, SGMSYS_PCS_SCRATCH, &ver);
	if (ret < 0)
		return ERR_PTR(ret);

	ver = FIELD_GET(SGMII_DEV_VERSION, ver);
	if (ver != 0x1) {
		dev_err(dev, "unknown PCS device version %04x\n", ver);
		return ERR_PTR(-ENODEV);
	}

	dev_dbg(dev, "MediaTek LynxI SGMII PCS (id 0x%08x, ver 0x%04x)\n", id,
		ver);

	if (prealloc) {
		mpcs = prealloc;
	} else {
		mpcs = kzalloc(sizeof(*mpcs), GFP_KERNEL);
		if (!mpcs)
			return ERR_PTR(-ENOMEM);
	};

	mpcs->dev = dev;
	mpcs->ana_rgc3 = ana_rgc3;
	mpcs->regmap = regmap;
	mpcs->flags = flags;
	mpcs->pcs.ops = &mtk_pcs_lynxi_ops;
	mpcs->pcs.neg_mode = true;
	mpcs->pcs.poll = true;
	mpcs->interface = PHY_INTERFACE_MODE_NA;
	mpcs->poll = true;
	mutex_init(&mpcs->regmap_lock);
	INIT_DELAYED_WORK(&mpcs->link_poll, mtk_pcs_lynxi_link_poll);

	return &mpcs->pcs;
};

struct phylink_pcs *mtk_pcs_lynxi_create(struct device *dev,
					 struct regmap *regmap, u32 ana_rgc3,
					 u32 flags)
{
	return mtk_pcs_lynxi_init(dev, regmap, ana_rgc3, flags, NULL);
}
EXPORT_SYMBOL(mtk_pcs_lynxi_create);

void mtk_pcs_lynxi_destroy(struct phylink_pcs *pcs)
{
	if (!pcs)
		return;

	kfree(pcs_to_mtk_pcs_lynxi(pcs));
}
EXPORT_SYMBOL(mtk_pcs_lynxi_destroy);

static int mtk_pcs_lynxi_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct mtk_pcs_lynxi *mpcs;
	struct phylink_pcs *pcs;
	struct regmap *regmap;
	u32 flags = 0;

	mpcs = devm_kzalloc(dev, sizeof(*mpcs), GFP_KERNEL);
	if (!mpcs)
		return -ENOMEM;

	mpcs->dev = dev;
	regmap = syscon_node_to_regmap(np->parent);
	if (IS_ERR(regmap))
		return PTR_ERR(regmap);

	if (of_property_read_bool(np->parent, "mediatek,pnswap"))
		flags |= MTK_SGMII_FLAG_PN_SWAP_TX | MTK_SGMII_FLAG_PN_SWAP_RX;
	else if (of_property_read_bool(np->parent, "mediatek,pnswap-tx"))
		flags |= MTK_SGMII_FLAG_PN_SWAP_TX;
	else if (of_property_read_bool(np->parent, "mediatek,pnswap-rx"))
		flags |= MTK_SGMII_FLAG_PN_SWAP_RX;

	if (of_property_read_bool(np->parent, "mediatek,phya_trx_ck"))
		flags |= MTK_SGMII_FLAG_PHYA_TRX_CK;

	if (of_parse_phandle(np->parent, "resets", 0)) {
		mpcs->rstc = of_reset_control_get_shared(np->parent, NULL);
		if (IS_ERR(mpcs->rstc))
			return PTR_ERR(mpcs->rstc);
	} else
		mpcs->rstc = NULL;

	reset_control_deassert(mpcs->rstc);
	mpcs->sgmii_sel = devm_clk_get_enabled(dev, "sgmii_sel");
	if (IS_ERR(mpcs->sgmii_sel))
		return PTR_ERR(mpcs->sgmii_sel);

	mpcs->sgmii_rx = devm_clk_get(dev, "sgmii_rx");
	if (IS_ERR(mpcs->sgmii_rx))
		return PTR_ERR(mpcs->sgmii_rx);

	mpcs->sgmii_tx = devm_clk_get(dev, "sgmii_tx");
	if (IS_ERR(mpcs->sgmii_tx))
		return PTR_ERR(mpcs->sgmii_tx);

	if (of_parse_phandle(dev->of_node, "phys", 0)) {
		mpcs->xfi_tphy = devm_of_phy_get(mpcs->dev, dev->of_node, NULL);
		if (IS_ERR(mpcs->xfi_tphy))
			return PTR_ERR(mpcs->xfi_tphy);
	} else
		mpcs->xfi_tphy = NULL;

	pcs = mtk_pcs_lynxi_init(dev, regmap, (uintptr_t)of_device_get_match_data(dev),
				 flags, mpcs);
	if (IS_ERR(pcs))
		return PTR_ERR(pcs);

	regmap_set_bits(mpcs->regmap, SGMSYS_QPHY_PWR_STATE_CTRL, SGMII_PHYA_PWD);

	platform_set_drvdata(pdev, mpcs);

	mutex_lock(&instance_mutex);
	list_add_tail(&mpcs->node, &mtk_pcs_lynxi_instances);
	mutex_unlock(&instance_mutex);

	return 0;
}

static void mtk_pcs_lynxi_remove(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mtk_pcs_lynxi *cur, *tmp;

	mutex_lock(&instance_mutex);
	list_for_each_entry_safe(cur, tmp, &mtk_pcs_lynxi_instances, node)
		if (cur->dev == dev) {
			list_del(&cur->node);
			kfree(cur);
			break;
		}
	mutex_unlock(&instance_mutex);
}

static const struct of_device_id mtk_pcs_lynxi_of_match[] = {
	{ .compatible = "mediatek,mt7987-sgmii", .data = (void *)MTK_NETSYS_V3_AMA_RGC3 },
	{ .compatible = "mediatek,mt7988-sgmii", .data = (void *)MTK_NETSYS_V3_AMA_RGC3 },
	{ /* sentinel */ },
};
MODULE_DEVICE_TABLE(of, mtk_pcs_lynxi_of_match);

struct phylink_pcs *mtk_pcs_lynxi_get(struct device *dev, struct device_node *np)
{
	struct platform_device *pdev;
	struct mtk_pcs_lynxi *mpcs;

	if (!np)
		return NULL;

	if (!of_device_is_available(np))
		return ERR_PTR(-ENODEV);

	if (!of_match_node(mtk_pcs_lynxi_of_match, np))
		return ERR_PTR(-EINVAL);

	pdev = of_find_device_by_node(np);
	if (!pdev || !platform_get_drvdata(pdev)) {
		if (pdev)
			put_device(&pdev->dev);
		return ERR_PTR(-EPROBE_DEFER);
	}

	mpcs = platform_get_drvdata(pdev);
	device_link_add(dev, mpcs->dev, DL_FLAG_AUTOREMOVE_CONSUMER);

	return &mpcs->pcs;
}
EXPORT_SYMBOL(mtk_pcs_lynxi_get);

void mtk_pcs_lynxi_put(struct phylink_pcs *pcs)
{
	struct mtk_pcs_lynxi *cur, *mpcs = NULL;

	if (!pcs)
		return;

	mutex_lock(&instance_mutex);
	list_for_each_entry(cur, &mtk_pcs_lynxi_instances, node)
		if (pcs == &cur->pcs) {
			mpcs = cur;
			break;
		}
	mutex_unlock(&instance_mutex);

	if (WARN_ON(!mpcs))
		return;

	put_device(mpcs->dev);
}
EXPORT_SYMBOL(mtk_pcs_lynxi_put);

static struct platform_driver mtk_pcs_lynxi_driver = {
	.driver = {
		.name			= "mtk-pcs-lynxi",
		.suppress_bind_attrs	= true,
		.of_match_table		= mtk_pcs_lynxi_of_match,
	},
	.probe = mtk_pcs_lynxi_probe,
	.remove_new = mtk_pcs_lynxi_remove,
};
module_platform_driver(mtk_pcs_lynxi_driver);

MODULE_AUTHOR("Daniel Golle <daniel@makrotopia.org>");
MODULE_DESCRIPTION("MediaTek SGMII library for LynxI");
MODULE_LICENSE("GPL");
