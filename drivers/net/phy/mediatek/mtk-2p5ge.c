// SPDX-License-Identifier: GPL-2.0+
#include <linux/bitfield.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/pinctrl/consumer.h>
#include <linux/phy.h>

#include "mtk.h"

#define MTK_2P5GPHY_ID_MT7988		0x00339c11

#define MT7988_2P5GE_PMB_FW		"mediatek/mt7988/i2p5ge-phy-pmb.bin"
#define MT7988_2P5GE_PMB_FW_SIZE	0x20000
#define MT7988_2P5GE_PMB_FW_BASE	0x0f100000
#define MT7988_2P5GE_PMB_FW_LEN		0x20000
#define MTK_2P5GPHY_MCU_CSR_BASE	0x0f0f0000
#define MTK_2P5GPHY_MCU_CSR_LEN		0x20
#define MD32_EN_CFG			0x18
#define   MD32_EN			BIT(0)

#define MTK_2P5GPHY_PMA_RX_BASE		0x0f080000
#define MTK_2P5GPHY_PMA_RX_LEN		0x1000
/* Slicer-error power at 2.5G, U(6.10), one register for each pair A to D */
#define SLICER_ERR_2500(pair)		(0xa58 + 4 * (pair))
#define   SLICER_ERR_MASK		GENMASK(15, 0)

#define BASE100T_STATUS_EXTEND		0x10
#define BASE1000T_STATUS_EXTEND		0x11
#define EXTEND_CTRL_AND_STATUS		0x16

#define PHY_AUX_CTRL_STATUS		0x1d
#define   PHY_AUX_DPX_MASK		GENMASK(5, 5)
#define   PHY_AUX_SPEED_MASK		GENMASK(4, 2)

/* Registers on MDIO_MMD_VEND1 */
#define MTK_PHY_LPI_PCS_DSP_CTRL		0x121
#define   MTK_PHY_LPI_SIG_EN_LO_THRESH100_MASK	GENMASK(12, 8)

#define MTK_PHY_HOST_CMD1		0x800e
#define MTK_PHY_HOST_CMD2		0x800f
/* Registers on Token Ring debug nodes */
/* ch_addr = 0x0, node_addr = 0xf, data_addr = 0x3c */
#define AUTO_NP_10XEN				BIT(6)

/* Slicer-error power at 1G, token ring channel 0x0, node 0x7 */
#define SLICER_ERR_1000_AB		0x20
#define SLICER_ERR_1000_CD		0x21
#define   SLICER_ERR_1000_AC_MASK	GENMASK(23, 12)
#define   SLICER_ERR_1000_BD_MASK	GENMASK(11, 0)

#define MTK_2P5GPHY_SQI_MAX		4
#define MTK_2P5GPHY_SQI_SAMPLES		16

/* SQI thresholds for the average slicer-error power of the worst pair, as raw
 * register values. A higher error is a worse signal:
 *   error >= [0]: SQI 0
 *   error >= [1]: SQI 1
 *   error >= [2]: SQI 2
 *   error >= [3]: SQI 3
 *   error <  [3]: SQI 4
 */

/* 2.5G, 16-bit value, 3 dB apart. With SNR = 10 * log10(65535 / error) they are
 * 22.8, 25.8, 28.8 and 31.8 dB.
 */
static const u16 mtk_2p5ge_sqi_err_2500[MTK_2P5GPHY_SQI_MAX] = {
	346, 173, 87, 43
};

/* 1G, 12-bit value, 1.5 dB apart */
static const u16 mtk_2p5ge_sqi_err_1000[MTK_2P5GPHY_SQI_MAX] = {
	146, 103, 73, 51
};

struct mtk_2p5ge_phy_priv {
	/* Must be first, mtk-phy-lib.c uses phydev->priv as this struct */
	struct mtk_socphy_priv socphy;
	void __iomem *pma_rx;
};

enum {
	PHY_AUX_SPD_10 = 0,
	PHY_AUX_SPD_100,
	PHY_AUX_SPD_1000,
	PHY_AUX_SPD_2500,
};

static int mt798x_2p5ge_phy_load_fw(struct phy_device *phydev)
{
	struct device *dev = &phydev->mdio.dev;
	void __iomem *mcu_csr_base, *pmb_addr;
	const struct firmware *fw;
	int ret, i;
	u32 reg;

	pmb_addr = ioremap(MT7988_2P5GE_PMB_FW_BASE, MT7988_2P5GE_PMB_FW_LEN);
	if (!pmb_addr)
		return -ENOMEM;
	mcu_csr_base = ioremap(MTK_2P5GPHY_MCU_CSR_BASE,
			       MTK_2P5GPHY_MCU_CSR_LEN);
	if (!mcu_csr_base) {
		ret = -ENOMEM;
		goto free_pmb;
	}

	ret = request_firmware_direct(&fw, MT7988_2P5GE_PMB_FW, dev);
	if (ret) {
		dev_err(dev, "failed to load firmware: %s, ret: %d\n",
			MT7988_2P5GE_PMB_FW, ret);
		goto free;
	}

	if (fw->size != MT7988_2P5GE_PMB_FW_SIZE) {
		dev_err(dev, "Firmware size 0x%zx != 0x%x\n",
			fw->size, MT7988_2P5GE_PMB_FW_SIZE);
		ret = -EINVAL;
		goto release_fw;
	}

	reg = readw(mcu_csr_base + MD32_EN_CFG);
	if (reg & MD32_EN) {
		phy_set_bits(phydev, MII_BMCR, BMCR_RESET);
		usleep_range(10000, 11000);
	}
	phy_set_bits(phydev, MII_BMCR, BMCR_PDOWN);

	/* Write magic number to safely stall MCU */
	phy_write_mmd(phydev, MDIO_MMD_VEND1, MTK_PHY_HOST_CMD1, 0x1100);
	phy_write_mmd(phydev, MDIO_MMD_VEND1, MTK_PHY_HOST_CMD2, 0x00df);

	for (i = 0; i < MT7988_2P5GE_PMB_FW_SIZE - 1; i += 4)
		writel(*((uint32_t *)(fw->data + i)), pmb_addr + i);

	writew(reg & ~MD32_EN, mcu_csr_base + MD32_EN_CFG);
	writew(reg | MD32_EN, mcu_csr_base + MD32_EN_CFG);
	phy_set_bits(phydev, MII_BMCR, BMCR_RESET);
	/* We need a delay here to stabilize initialization of MCU */
	usleep_range(7000, 8000);

	dev_info(dev, "Firmware date code: %x/%x/%x, version: %x.%x\n",
		 be16_to_cpu(*((__be16 *)(fw->data +
					  MT7988_2P5GE_PMB_FW_SIZE - 8))),
		 *(fw->data + MT7988_2P5GE_PMB_FW_SIZE - 6),
		 *(fw->data + MT7988_2P5GE_PMB_FW_SIZE - 5),
		 *(fw->data + MT7988_2P5GE_PMB_FW_SIZE - 2),
		 *(fw->data + MT7988_2P5GE_PMB_FW_SIZE - 1));

release_fw:
	release_firmware(fw);
free:
	iounmap(mcu_csr_base);
free_pmb:
	iounmap(pmb_addr);

	return ret;
}

static int mt798x_2p5ge_phy_config_init(struct phy_device *phydev)
{
	/* Check if PHY interface type is compatible */
	if (phydev->interface != PHY_INTERFACE_MODE_INTERNAL)
		return -ENODEV;

	phy_modify_mmd(phydev, MDIO_MMD_VEND1, MTK_PHY_LPI_PCS_DSP_CTRL,
		       MTK_PHY_LPI_SIG_EN_LO_THRESH100_MASK, 0);

	/* Enable 16-bit next page exchange bit if 1000-BT isn't advertising */
	mtk_tr_modify(phydev, 0x0, 0xf, 0x3c, AUTO_NP_10XEN,
		      FIELD_PREP(AUTO_NP_10XEN, 0x1));

	/* Enable HW auto downshift */
	phy_modify_paged(phydev, MTK_PHY_PAGE_EXTENDED_1,
			 MTK_PHY_AUX_CTRL_AND_STATUS,
			 0, MTK_PHY_ENABLE_DOWNSHIFT);

	return 0;
}

static int mt798x_2p5ge_phy_config_aneg(struct phy_device *phydev)
{
	bool changed = false;
	u32 adv;
	int ret;

	ret = genphy_c45_an_config_aneg(phydev);
	if (ret < 0)
		return ret;
	if (ret > 0)
		changed = true;

	/* Clause 45 doesn't define 1000BaseT support. Use Clause 22 instead in
	 * our design.
	 */
	adv = linkmode_adv_to_mii_ctrl1000_t(phydev->advertising);
	ret = phy_modify_changed(phydev, MII_CTRL1000, ADVERTISE_1000FULL, adv);
	if (ret < 0)
		return ret;
	if (ret > 0)
		changed = true;

	return genphy_c45_check_and_restart_aneg(phydev, changed);
}

static int mt798x_2p5ge_phy_get_features(struct phy_device *phydev)
{
	int ret;

	ret = genphy_c45_pma_read_abilities(phydev);
	if (ret)
		return ret;

	/* This phy can't handle collision, and neither can (XFI)MAC it's
	 * connected to. Although it can do HDX handshake, it doesn't support
	 * CSMA/CD that HDX requires.
	 */
	linkmode_clear_bit(ETHTOOL_LINK_MODE_100baseT_Half_BIT,
			   phydev->supported);

	return 0;
}

static int mt798x_2p5ge_phy_read_status(struct phy_device *phydev)
{
	int ret;

	/* When MDIO_STAT1_LSTATUS is raised genphy_c45_read_link(), this phy
	 * actually hasn't finished AN. So use CL22's link update function
	 * instead.
	 */
	ret = genphy_update_link(phydev);
	if (ret)
		return ret;

	phydev->speed = SPEED_UNKNOWN;
	phydev->duplex = DUPLEX_UNKNOWN;
	phydev->pause = 0;
	phydev->asym_pause = 0;

	/* We'll read link speed through vendor specific registers down below.
	 * So remove phy_resolve_aneg_linkmode (AN on) & genphy_c45_read_pma
	 * (AN off).
	 */
	if (phydev->autoneg == AUTONEG_ENABLE && phydev->autoneg_complete) {
		ret = genphy_c45_read_lpa(phydev);
		if (ret < 0)
			return ret;

		/* Clause 45 doesn't define 1000BaseT support. Read the link
		 * partner's 1G advertisement via Clause 22.
		 */
		ret = phy_read(phydev, MII_STAT1000);
		if (ret < 0)
			return ret;
		mii_stat1000_mod_linkmode_lpa_t(phydev->lp_advertising, ret);
	} else if (phydev->autoneg == AUTONEG_DISABLE) {
		linkmode_zero(phydev->lp_advertising);
	}

	if (phydev->link) {
		ret = phy_read(phydev, PHY_AUX_CTRL_STATUS);
		if (ret < 0)
			return ret;

		switch (FIELD_GET(PHY_AUX_SPEED_MASK, ret)) {
		case PHY_AUX_SPD_10:
			phydev->speed = SPEED_10;
			break;
		case PHY_AUX_SPD_100:
			phydev->speed = SPEED_100;
			break;
		case PHY_AUX_SPD_1000:
			phydev->speed = SPEED_1000;
			break;
		case PHY_AUX_SPD_2500:
			phydev->speed = SPEED_2500;
			break;
		}

		phydev->duplex = DUPLEX_FULL;
		phydev->rate_matching = RATE_MATCH_PAUSE;
	}

	return 0;
}

static int mt798x_2p5ge_phy_get_rate_matching(struct phy_device *phydev,
					      phy_interface_t iface)
{
	return RATE_MATCH_PAUSE;
}

static const unsigned long supported_triggers =
	BIT(TRIGGER_NETDEV_FULL_DUPLEX) |
	BIT(TRIGGER_NETDEV_LINK)        |
	BIT(TRIGGER_NETDEV_LINK_10)     |
	BIT(TRIGGER_NETDEV_LINK_100)    |
	BIT(TRIGGER_NETDEV_LINK_1000)   |
	BIT(TRIGGER_NETDEV_LINK_2500)   |
	BIT(TRIGGER_NETDEV_RX)          |
	BIT(TRIGGER_NETDEV_TX);

static int mt798x_2p5ge_phy_led_blink_set(struct phy_device *phydev, u8 index,
					  unsigned long *delay_on,
					  unsigned long *delay_off)
{
	bool blinking = false;
	int err = 0;

	err = mtk_phy_led_num_dly_cfg(index, delay_on, delay_off, &blinking);
	if (err < 0)
		return err;

	err = mtk_phy_hw_led_blink_set(phydev, index, blinking);
	if (err)
		return err;

	if (blinking)
		mtk_phy_hw_led_on_set(phydev, index, MTK_2P5GPHY_LED_ON_MASK,
				      false);

	return 0;
}

static int mt798x_2p5ge_phy_led_brightness_set(struct phy_device *phydev,
					       u8 index,
					       enum led_brightness value)
{
	int err;

	err = mtk_phy_hw_led_blink_set(phydev, index, false);
	if (err)
		return err;

	return mtk_phy_hw_led_on_set(phydev, index, MTK_2P5GPHY_LED_ON_MASK,
				     (value != LED_OFF));
}

static int mt798x_2p5ge_phy_led_hw_is_supported(struct phy_device *phydev,
						u8 index, unsigned long rules)
{
	return mtk_phy_led_hw_is_supported(phydev, index, rules,
					   supported_triggers);
}

static int mt798x_2p5ge_phy_led_hw_control_get(struct phy_device *phydev,
					       u8 index, unsigned long *rules)
{
	return mtk_phy_led_hw_ctrl_get(phydev, index, rules,
				       MTK_2P5GPHY_LED_ON_SET,
				       MTK_2P5GPHY_LED_RX_BLINK_SET,
				       MTK_2P5GPHY_LED_TX_BLINK_SET);
};

static int mt798x_2p5ge_phy_led_hw_control_set(struct phy_device *phydev,
					       u8 index, unsigned long rules)
{
	return mtk_phy_led_hw_ctrl_set(phydev, index, rules,
				       MTK_2P5GPHY_LED_ON_SET,
				       MTK_2P5GPHY_LED_RX_BLINK_SET,
				       MTK_2P5GPHY_LED_TX_BLINK_SET);
};

static int mt798x_2p5ge_phy_probe(struct phy_device *phydev)
{
	struct mtk_2p5ge_phy_priv *priv;
	struct pinctrl *pinctrl;
	int ret;

	switch (phydev->drv->phy_id) {
	case MTK_2P5GPHY_ID_MT7988:
		/* This built-in 2.5GbE hardware only sets MDIO_DEVS_PMAPMD.
		 * Set the rest by this driver since PCS/AN/VEND1/VEND2 MDIO
		 * manageable devices actually exist.
		 */
		phydev->c45_ids.mmds_present |= MDIO_DEVS_PCS |
						MDIO_DEVS_AN |
						MDIO_DEVS_VEND1 |
						MDIO_DEVS_VEND2;
		break;
	default:
		return -EINVAL;
	}

	ret = mt798x_2p5ge_phy_load_fw(phydev);
	if (ret < 0)
		return ret;

	/* Setup LED. On default, LED0 is on/off when link is up/down. As for
	 * LED1, it blinks as tx/rx transmission takes place.
	 */
	phy_set_bits_mmd(phydev, MDIO_MMD_VEND2, MTK_PHY_LED0_ON_CTRL,
			 MTK_PHY_LED_ON_POLARITY | MTK_2P5GPHY_LED_ON_SET);
	phy_clear_bits_mmd(phydev, MDIO_MMD_VEND2, MTK_PHY_LED0_BLINK_CTRL,
			   MTK_2P5GPHY_LED_TX_BLINK_SET |
			   MTK_2P5GPHY_LED_RX_BLINK_SET);
	phy_clear_bits_mmd(phydev, MDIO_MMD_VEND2, MTK_PHY_LED1_ON_CTRL,
			   MTK_PHY_LED_ON_FDX | MTK_PHY_LED_ON_HDX |
			   MTK_2P5GPHY_LED_ON_SET);
	phy_set_bits_mmd(phydev, MDIO_MMD_VEND2, MTK_PHY_LED1_BLINK_CTRL,
			 MTK_2P5GPHY_LED_TX_BLINK_SET |
			 MTK_2P5GPHY_LED_RX_BLINK_SET);

	/* Switch pinctrl after setting polarity to avoid bogus blinking */
	pinctrl = devm_pinctrl_get_select(&phydev->mdio.dev, "i2p5gbe-led");
	if (IS_ERR(pinctrl))
		dev_err(&phydev->mdio.dev, "Fail to set LED pins!\n");

	priv = devm_kzalloc_obj(&phydev->mdio.dev, struct mtk_2p5ge_phy_priv);
	if (!priv)
		return -ENOMEM;

	priv->pma_rx = devm_ioremap(&phydev->mdio.dev, MTK_2P5GPHY_PMA_RX_BASE,
				    MTK_2P5GPHY_PMA_RX_LEN);
	if (!priv->pma_rx)
		return -ENOMEM;

	phydev->priv = priv;

	mtk_phy_leds_state_init(phydev);

	return 0;
}

/* phydev->link and phydev->speed can be out of date, so ask the PHY if the link
 * is up at this speed. The duplex bit is set only while the link is up. Do not
 * read BMSR here: its link bit is latched, and phylib would miss a link drop.
 */
static int mtk_2p5ge_check_link(struct phy_device *phydev, int aux_speed)
{
	int ret;

	ret = phy_read(phydev, PHY_AUX_CTRL_STATUS);
	if (ret < 0)
		return ret;

	if (!(ret & PHY_AUX_DPX_MASK) ||
	    FIELD_GET(PHY_AUX_SPEED_MASK, ret) != aux_speed)
		return -ENETDOWN;

	return 0;
}

/* These registers can be read only while the link is up at 2.5G. At any other
 * time each read stalls the CPU for more than a second and returns 0xdeadbeef.
 */
static int mtk_2p5ge_read_slicer_err_2500(struct phy_device *phydev, u32 *err)
{
	struct mtk_2p5ge_phy_priv *priv = phydev->priv;
	int i, ret;
	u32 reg;

	ret = mtk_2p5ge_check_link(phydev, PHY_AUX_SPD_2500);
	if (ret < 0)
		return ret;

	for (i = 0; i < 4; i++) {
		reg = readl(priv->pma_rx + SLICER_ERR_2500(i));
		/* The link went down after the check */
		if (reg == 0xdeadbeef)
			return -ENETDOWN;

		err[i] = FIELD_GET(SLICER_ERR_MASK, reg);
	}

	return 0;
}

static int mtk_2p5ge_read_slicer_err_1000(struct phy_device *phydev, u32 *err)
{
	u32 reg;
	int ret;

	ret = mtk_2p5ge_check_link(phydev, PHY_AUX_SPD_1000);
	if (ret < 0)
		return ret;

	ret = mtk_tr_read(phydev, 0x0, 0x7, SLICER_ERR_1000_AB, &reg);
	if (ret < 0)
		return ret;

	err[0] = FIELD_GET(SLICER_ERR_1000_AC_MASK, reg);
	err[1] = FIELD_GET(SLICER_ERR_1000_BD_MASK, reg);

	ret = mtk_tr_read(phydev, 0x0, 0x7, SLICER_ERR_1000_CD, &reg);
	if (ret < 0)
		return ret;

	err[2] = FIELD_GET(SLICER_ERR_1000_AC_MASK, reg);
	err[3] = FIELD_GET(SLICER_ERR_1000_BD_MASK, reg);

	return 0;
}

/* Read one sample of the slicer-error power of each pair, A to D */
static int mtk_2p5ge_read_slicer_err(struct phy_device *phydev, u32 *err)
{
	switch (phydev->speed) {
	case SPEED_2500:
		return mtk_2p5ge_read_slicer_err_2500(phydev, err);
	case SPEED_1000:
		return mtk_2p5ge_read_slicer_err_1000(phydev, err);
	default:
		return -EOPNOTSUPP;
	}
}

static int mt798x_2p5ge_phy_get_sqi(struct phy_device *phydev)
{
	const u16 *thresholds;
	int i, pair, ret, sqi;
	u32 err[4], sum[4] = {};
	u32 worst = 0;

	for (i = 0; i < MTK_2P5GPHY_SQI_SAMPLES; i++) {
		if (i)
			fsleep(100);

		ret = mtk_2p5ge_read_slicer_err(phydev, err);
		if (ret < 0)
			return ret;

		for (pair = 0; pair < 4; pair++)
			sum[pair] += err[pair];
	}

	/* There is one SQI for the link, so report the worst pair */
	for (pair = 0; pair < 4; pair++)
		worst = max(worst, sum[pair]);

	if (phydev->speed == SPEED_2500)
		thresholds = mtk_2p5ge_sqi_err_2500;
	else
		thresholds = mtk_2p5ge_sqi_err_1000;

	/* Compare sums instead of averages, to not round */
	for (sqi = 0; sqi < MTK_2P5GPHY_SQI_MAX; sqi++)
		if (worst >= thresholds[sqi] * MTK_2P5GPHY_SQI_SAMPLES)
			break;

	return sqi;
}

static int mt798x_2p5ge_phy_get_sqi_max(struct phy_device *phydev)
{
	return MTK_2P5GPHY_SQI_MAX;
}

static int mt798x_2p5ge_phy_get_mse_capability(struct phy_device *phydev,
					       struct phy_mse_capability *cap)
{
	switch (phydev->speed) {
	case SPEED_2500:
		cap->max_average_mse = FIELD_MAX(SLICER_ERR_MASK);
		cap->num_symbols = 400;
		break;
	case SPEED_1000:
		cap->max_average_mse = FIELD_MAX(SLICER_ERR_1000_AC_MASK);
		cap->num_symbols = 250;
		break;
	default:
		return -EOPNOTSUPP;
	}

	/* Estimates: at 2.5G the value changes about every 2 us. The interval
	 * at 1G is too short to measure over MDIO, so assume the same. The
	 * number of symbols follows from 200 MBd at 2.5G and 125 MBd at 1G.
	 */
	cap->refresh_rate_ps = 2000000;
	cap->supported_caps = PHY_MSE_CAP_CHANNEL_A | PHY_MSE_CAP_CHANNEL_B |
			      PHY_MSE_CAP_CHANNEL_C | PHY_MSE_CAP_CHANNEL_D |
			      PHY_MSE_CAP_AVG;

	return 0;
}

static int mt798x_2p5ge_phy_get_mse_snapshot(struct phy_device *phydev,
					     enum phy_mse_channel channel,
					     struct phy_mse_snapshot *snapshot)
{
	u32 err[4];
	int ret;

	if (channel > PHY_MSE_CHANNEL_D)
		return -EOPNOTSUPP;

	ret = mtk_2p5ge_read_slicer_err(phydev, err);
	if (ret < 0)
		return ret;

	snapshot->average_mse = err[channel - PHY_MSE_CHANNEL_A];

	return 0;
}

static struct phy_driver mtk_2p5gephy_driver[] = {
	{
		PHY_ID_MATCH_MODEL(MTK_2P5GPHY_ID_MT7988),
		.name = "MediaTek MT7988 2.5GbE PHY",
		.probe = mt798x_2p5ge_phy_probe,
		.config_init = mt798x_2p5ge_phy_config_init,
		.config_aneg = mt798x_2p5ge_phy_config_aneg,
		.get_features = mt798x_2p5ge_phy_get_features,
		.read_status = mt798x_2p5ge_phy_read_status,
		.get_rate_matching = mt798x_2p5ge_phy_get_rate_matching,
		.suspend = genphy_suspend,
		.resume = genphy_resume,
		.read_page = mtk_phy_read_page,
		.write_page = mtk_phy_write_page,
		.led_blink_set = mt798x_2p5ge_phy_led_blink_set,
		.led_brightness_set = mt798x_2p5ge_phy_led_brightness_set,
		.led_hw_is_supported = mt798x_2p5ge_phy_led_hw_is_supported,
		.led_hw_control_get = mt798x_2p5ge_phy_led_hw_control_get,
		.led_hw_control_set = mt798x_2p5ge_phy_led_hw_control_set,
		.get_sqi = mt798x_2p5ge_phy_get_sqi,
		.get_sqi_max = mt798x_2p5ge_phy_get_sqi_max,
		.get_mse_capability = mt798x_2p5ge_phy_get_mse_capability,
		.get_mse_snapshot = mt798x_2p5ge_phy_get_mse_snapshot,
	},
};

module_phy_driver(mtk_2p5gephy_driver);

static struct mdio_device_id __maybe_unused mtk_2p5ge_phy_tbl[] = {
	{ PHY_ID_MATCH_VENDOR(0x00339c00) },
	{ }
};

MODULE_DESCRIPTION("MediaTek 2.5Gb Ethernet PHY driver");
MODULE_AUTHOR("SkyLake Huang <SkyLake.Huang@mediatek.com>");
MODULE_LICENSE("GPL");

MODULE_DEVICE_TABLE(mdio, mtk_2p5ge_phy_tbl);
MODULE_FIRMWARE(MT7988_2P5GE_PMB_FW);
