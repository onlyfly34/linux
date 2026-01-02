/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __LINUX_PCS_MTK_USXGMII_H
#define __LINUX_PCS_MTK_USXGMII_H

#include <linux/phylink.h>

/* struct mtk_usxgmii_pcs - This structure holds each usxgmii PCS
 * @pcs:		Phylink PCS structure
 * @dev:		Pointer to device structure
 * @base:		IO memory to access PCS hardware
 * @clk:		Pointer to USXGMII clk
 * @reset:		Pointer to USXGMII reset control
 * @interface:		Currently selected interface mode
 * @neg_mode:		Currently used phylink neg_mode
 * @node:		List node
 */
struct mtk_usxgmii_pcs {
	struct phylink_pcs		pcs;
	struct device			*dev;
	void __iomem			*base;
	struct clk			*clk;
	struct reset_control		*reset;
	struct phy			*xfi_tphy;
	phy_interface_t			interface;
	unsigned int			polarity;
	unsigned int			neg_mode;
	bool				poll;
	struct delayed_work		link_poll;
	struct phylink_link_state	state;
	struct mutex			regmap_lock;
	struct list_head		node;
};

struct mtk_usxgmii_pcs *pcs_to_mtk_usxgmii_pcs(struct phylink_pcs *pcs);

/**
 * mtk_usxgmii_select_pcs() - Get MediaTek PCS instance
 * @np:		Pointer to device node indentifying a MediaTek USXGMII PCS
 * @mode:	Ethernet PHY interface mode
 *
 * Return PCS identified by a device node and the PHY interface mode in use
 *
 * Return:	Pointer to phylink PCS instance of NULL
 */
#if IS_ENABLED(CONFIG_PCS_MTK_USXGMII)
struct phylink_pcs *mtk_usxgmii_pcs_get(struct device *dev, struct device_node *np);
void mtk_usxgmii_pcs_put(struct phylink_pcs *pcs);
#else
static inline struct phylink_pcs *mtk_usxgmii_pcs_get(struct device *dev, struct device_node *np)
{
	return NULL;
}
static inline void mtk_usxgmii_pcs_put(struct phylink_pcs *pcs) { }
#endif /* IS_ENABLED(CONFIG_PCS_MTK_USXGMII) */

#endif /* __LINUX_PCS_MTK_USXGMII_H */
