/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __LINUX_PCS_MTK_LYNXI_H
#define __LINUX_PCS_MTK_LYNXI_H

#include <linux/phylink.h>
#include <linux/regmap.h>

/* struct mtk_pcs_lynxi -  This structure holds each sgmii regmap andassociated
 *                         data
 * @regmap:                The register map pointing at the range used to setup
 *                         SGMII modes
 * @dev:                   Pointer to device owning the PCS
 * @ana_rgc3:              The offset of register ANA_RGC3 relative to regmap
 * @interface:             Currently configured interface mode
 * @pcs:                   Phylink PCS structure
 * @flags:                 Flags indicating hardware properties
 * @rstc:                  Reset controller
 * @sgmii_sel:             SGMII Register Clock
 * @sgmii_rx:              SGMII RX Clock
 * @sgmii_tx:              SGMII TX Clock
 * @state:                 Link state cached by the link_poll worker.
 * @node:                  List node
 */
struct mtk_pcs_lynxi {
	struct regmap		*regmap;
	struct device		*dev;
	u32			ana_rgc3;
	phy_interface_t		interface;
	struct			phylink_pcs pcs;
	u32			flags;
	unsigned int		neg_mode;
	__ETHTOOL_DECLARE_LINK_MODE_MASK(advertising);
	struct reset_control	*rstc;
	struct clk		*sgmii_sel;
	struct clk		*sgmii_rx;
	struct clk		*sgmii_tx;
	struct phy		*xfi_tphy;
	bool			poll;
	struct delayed_work	link_poll;
	struct phylink_link_state	state;
	struct mutex		regmap_lock;
	struct list_head	node;
};

struct mtk_pcs_lynxi *pcs_to_mtk_pcs_lynxi(struct phylink_pcs *pcs);

#define MTK_SGMII_FLAG_PN_SWAP_TX BIT(0)
#define MTK_SGMII_FLAG_PN_SWAP_RX BIT(1)
#define MTK_SGMII_FLAG_PHYA_TRX_CK BIT(2)
struct phylink_pcs *mtk_pcs_lynxi_create(struct device *dev,
					 struct regmap *regmap,
					 u32 ana_rgc3, u32 flags);
void mtk_pcs_lynxi_destroy(struct phylink_pcs *pcs);

#if IS_ENABLED(CONFIG_PCS_MTK_LYNXI)
struct phylink_pcs *mtk_pcs_lynxi_get(struct device *dev, struct device_node *np);
void mtk_pcs_lynxi_put(struct phylink_pcs *pcs);
#else
static inline struct phylink_pcs *mtk_pcs_lynxi_get(struct device *dev, struct device_node *np)
{
	return NULL;
}
static inline void mtk_pcs_lynxi_put(struct phylink_pcs *pcs) { }
#endif /* IS_ENABLED(CONFIG_PCS_MTK_LYNXI) */
#endif
