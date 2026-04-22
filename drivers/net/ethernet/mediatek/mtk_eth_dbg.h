/* SPDX-License-Identifier: GPL-2.0-only */
/*
 *   Copyright (C) 2025 MediaTek Inc.
 */

#ifndef MTK_ETH_DBG_H
#define MTK_ETH_DBG_H

/* Debug Purpose Register */
#define MTK_SGMII_FALSE_CARRIER_CNT(x)	(0x10060028 + ((x) * 0x10000))
#define MTK_SGMII_EFUSE			0x11D008C8

#define REG_ESW_MAX			0xFC
#define MTKETH_ESW_REG_READ		0x89F1
#define MTKETH_ESW_REG_WRITE		0x89F2
#define MTKETH_MII_READ			0x89F3
#define MTKETH_MII_WRITE		0x89F4
#define MTKETH_MII_READ_CL45		0x89FC
#define MTKETH_MII_WRITE_CL45		0x89FD

#define PROCREG_ESW_CNT			"esw_cnt"
#define PROCREG_MAC_CNT			"mac_cnt"
#define PROCREG_XFI_CNT			"xfi_cnt"
#define PROCREG_TXFULL_CNT		"tx_full_cnt"
#define PROCREG_TXRING			"tx_ring"
#define PROCREG_HWTXRING		"hwtx_ring"
#define PROCREG_RXRING			"rx_ring"
#define PROCREG_DIR			"mtketh"
#define PROCREG_DBG_REGS		"dbg_regs"
#define PROCREG_RSS_CTRL		"rss_ctrl"
#define PROCREG_HW_LRO_STATS		"hw_lro_stats"
#define PROCREG_HW_LRO_AUTO_TLB		"hw_lro_auto_tlb"

/* GMAC MIB Register */
#define MTK_MAC_MIB_BASE(x)		(0x10400 + (x * 0x60))
#define MTK_MAC_RX_UC_PKT_CNT_L		0x00
#define MTK_MAC_RX_UC_PKT_CNT_H		0x04
#define MTK_MAC_RX_UC_BYTE_CNT_L	0x08
#define MTK_MAC_RX_UC_BYTE_CNT_H	0x0c
#define MTK_MAC_RX_MC_PKT_CNT_L		0x10
#define MTK_MAC_RX_MC_PKT_CNT_H		0x14
#define MTK_MAC_RX_MC_BYTE_CNT_L	0x18
#define MTK_MAC_RX_MC_BYTE_CNT_H	0x1c
#define MTK_MAC_RX_BC_PKT_CNT_L		0x20
#define MTK_MAC_RX_BC_PKT_CNT_H		0x24
#define MTK_MAC_RX_BC_BYTE_CNT_L	0x28
#define MTK_MAC_RX_BC_BYTE_CNT_H	0x2c
#define MTK_MAC_TX_UC_PKT_CNT_L		0x30
#define MTK_MAC_TX_UC_PKT_CNT_H		0x34
#define MTK_MAC_TX_UC_BYTE_CNT_L	0x38
#define MTK_MAC_TX_UC_BYTE_CNT_H	0x3c
#define MTK_MAC_TX_MC_PKT_CNT_L		0x40
#define MTK_MAC_TX_MC_PKT_CNT_H		0x44
#define MTK_MAC_TX_MC_BYTE_CNT_L	0x48
#define MTK_MAC_TX_MC_BYTE_CNT_H	0x4c
#define MTK_MAC_TX_BC_PKT_CNT_L		0x50
#define MTK_MAC_TX_BC_PKT_CNT_H		0x54
#define MTK_MAC_TX_BC_BYTE_CNT_L	0x58
#define MTK_MAC_TX_BC_BYTE_CNT_H	0x5c

/* XFI MAC MIB Register */
#define MTK_XFI_MIB_BASE(x)		(MTK_XMAC_MCR(x))
#define MTK_XFI_CNT_CTRL		0x100
#define MTK_XFI_TX_PKT_CNT		0x108
#define MTK_XFI_TX_ETH_CNT		0x114
#define MTK_XFI_TX_PAUSE_CNT		0x120
#define MTK_XFI_TX_BYTE_CNT		0x134
#define MTK_XFI_TX_UC_PKT_CNT_L		0x150
#define MTK_XFI_TX_UC_PKT_CNT_H		0x154
#define MTK_XFI_TX_UC_BYTE_CNT_L	0x158
#define MTK_XFI_TX_UC_BYTE_CNT_H	0x15c
#define MTK_XFI_TX_MC_PKT_CNT_L		0x160
#define MTK_XFI_TX_MC_PKT_CNT_H		0x164
#define MTK_XFI_TX_MC_BYTE_CNT_L	0x168
#define MTK_XFI_TX_MC_BYTE_CNT_H	0x16c
#define MTK_XFI_TX_BC_PKT_CNT_L		0x170
#define MTK_XFI_TX_BC_PKT_CNT_H		0x174
#define MTK_XFI_TX_BC_BYTE_CNT_L	0x178
#define MTK_XFI_TX_BC_BYTE_CNT_H	0x17c

#define MTK_XFI_RX_PKT_CNT		0x188
#define MTK_XFI_RX_ETH_CNT		0x18c
#define MTK_XFI_RX_PAUSE_CNT		0x190
#define MTK_XFI_RX_LEN_ERR_CNT		0x194
#define MTK_XFI_RX_CRC_ERR_CNT		0x198
#define MTK_XFI_RX_BYTE_CNT		0x1ac
#define MTK_XFI_RX_RUNT_PKT_CNT		0x1bc
#define MTK_XFI_RX_UC_PKT_CNT_L		0x1c0
#define MTK_XFI_RX_UC_PKT_CNT_H		0x1c4
#define MTK_XFI_RX_UC_BYTE_CNT_L	0x1c8
#define MTK_XFI_RX_UC_BYTE_CNT_H	0x1cc
#define MTK_XFI_RX_MC_PKT_CNT_L		0x1d0
#define MTK_XFI_RX_MC_PKT_CNT_H		0x1d4
#define MTK_XFI_RX_MC_BYTE_CNT_L	0x1d8
#define MTK_XFI_RX_MC_BYTE_CNT_H	0x1dc
#define MTK_XFI_RX_BC_PKT_CNT_L		0x1e0
#define MTK_XFI_RX_BC_PKT_CNT_H		0x1e4
#define MTK_XFI_RX_BC_BYTE_CNT_L	0x1e8
#define MTK_XFI_RX_BC_BYTE_CNT_H	0x1ec
#define MTK_XFI_RX_UC_DROP_CNT		0x200
#define MTK_XFI_RX_BC_DROP_CNT		0x204
#define MTK_XFI_RX_MC_DROP_CNT		0x208
#define MTK_XFI_RX_ALL_DROP_CNT		0x20c

#define MAC_MIB_READ32(id, reg, mask)				\
({								\
	FIELD_GET(mask, mtk_r32(eth, MTK_MAC_MIB_BASE(id) +	\
				MTK_MAC_##reg##_L) +		\
})

#define MAC_MIB_READ64(id, reg, mask)				\
({								\
	mtk_r32(eth, MTK_MAC_MIB_BASE(id) +			\
		MTK_MAC_##reg##_L) +				\
	((u64)mtk_r32(eth, MTK_MAC_MIB_BASE(id) +		\
		      MTK_MAC_##reg##_H) << 32);		\
})

#define PRINT_FORMATTED_MAC_MIB(m, reg, field)			\
({								\
	seq_printf(m, "| MAC%d_%s	: %010llu |\n",		\
		   gdm_id + 1, #reg,				\
		   gmac_hw_stats[gdm_id].field);		\
})

#define XFI_MIB_READ32(id, reg, mask)				\
({								\
	FIELD_GET(mask, mtk_r32(eth, MTK_XFI_MIB_BASE(id) +	\
				MTK_XFI_##reg));		\
})

#define XFI_MIB_READ64(id, reg)					\
({								\
	mtk_r32(eth, MTK_XFI_MIB_BASE(id) +			\
		MTK_XFI_##reg##_L) +				\
	((u64)mtk_r32(eth, MTK_XFI_MIB_BASE(id) +		\
		      MTK_XFI_##reg##_H) << 32);		\
})

#define PRINT_FORMATTED_XFI_MIB(m, reg, field)			\
({								\
	seq_printf(m, "| XFI%d_%s	: %010llu |\n",		\
		   gdm_id, #reg,				\
		   xmac_hw_stats[gdm_id].field);		\
})

/* HW LRO flush reason */
#define MTK_HW_LRO_AGG_FLUSH		(1)
#define MTK_HW_LRO_AGE_FLUSH		(2)
#define MTK_HW_LRO_NOT_IN_SEQ_FLUSH	(3)
#define MTK_HW_LRO_TIMESTAMP_FLUSH	(4)
#define MTK_HW_LRO_NON_RULE_FLUSH	(5)

#define SET_PDMA_RXRING_MAX_AGG_CNT(eth, x, y)						\
{											\
	u32 reg_val1, reg_val2;								\
	if (MTK_HAS_CAPS(eth->soc->caps, MTK_GLO_MEM_ACCESS)) {				\
		reg_val1 = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);		\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_READ);		\
		mtk_w32(eth, reg_val1, MTK_GLO_MEM_CTRL);				\
		reg_val1 = mtk_r32(eth, MTK_GLO_MEM_DATA(1));				\
		reg_val1 &= ~MTK_RING_MAX_AGG_CNT;					\
		reg_val1 |= FIELD_PREP(MTK_RING_MAX_AGG_CNT, y);			\
		mtk_w32(eth, reg_val1, MTK_GLO_MEM_DATA(1));				\
		reg_val1 = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);		\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_WRITE);		\
		mtk_w32(eth, reg_val1, MTK_GLO_MEM_CTRL);				\
	} else {									\
		reg_val1 = mtk_r32(eth, MTK_LRO_CTRL_DW2_CFG(x));			\
		reg_val2 = mtk_r32(eth, MTK_LRO_CTRL_DW3_CFG(x));			\
		reg_val1 &= ~MTK_LRO_RING_AGG_CNT_L_MASK;				\
		reg_val2 &= ~MTK_LRO_RING_AGG_CNT_H_MASK;				\
		reg_val1 |= ((y) & 0x3f) << MTK_LRO_RING_AGG_CNT_L_OFFSET;		\
		reg_val2 |= (((y) >> 6) & 0x03) <<					\
			     MTK_LRO_RING_AGG_CNT_H_OFFSET;				\
		mtk_w32(eth, reg_val1, MTK_LRO_CTRL_DW2_CFG(x));			\
		mtk_w32(eth, reg_val2, MTK_LRO_CTRL_DW3_CFG(x));			\
	}										\
}

#define SET_PDMA_RXRING_AGG_TIME(eth, x, y)						\
{											\
	u32 reg_val;									\
	if (MTK_HAS_CAPS(eth->soc->caps, MTK_GLO_MEM_ACCESS)) {				\
		reg_val = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);			\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_READ);		\
		mtk_w32(eth, reg_val, MTK_GLO_MEM_CTRL);				\
		reg_val = mtk_r32(eth, MTK_GLO_MEM_DATA(0));				\
		reg_val &= ~MTK_RING_MAX_AGG_TIME_V2;					\
		reg_val |= FIELD_PREP(MTK_RING_MAX_AGG_TIME_V2, y);			\
		mtk_w32(eth, reg_val, MTK_GLO_MEM_DATA(0));				\
		reg_val = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);			\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_WRITE);		\
		mtk_w32(eth, reg_val, MTK_GLO_MEM_CTRL);				\
	} else {									\
		reg_val = mtk_r32(eth, MTK_LRO_CTRL_DW2_CFG(x));			\
		reg_val &= ~MTK_LRO_RING_AGG_TIME_MASK;					\
		reg_val |= ((y) & 0xffff) << MTK_LRO_RING_AGG_TIME_OFFSET;		\
		mtk_w32(eth, reg_val, MTK_LRO_CTRL_DW2_CFG(x));				\
	}										\
}

#define SET_PDMA_RXRING_AGE_TIME(eth, x, y)						\
{											\
	u32 reg_val1, reg_val2;								\
	if (MTK_HAS_CAPS(eth->soc->caps, MTK_GLO_MEM_ACCESS)) {				\
		reg_val1 = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);		\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_READ);		\
		mtk_w32(eth, reg_val1, MTK_GLO_MEM_CTRL);				\
		reg_val1 = mtk_r32(eth, MTK_GLO_MEM_DATA(0));				\
		reg_val1 &= ~MTK_RING_AGE_TIME;						\
		reg_val1 |= FIELD_PREP(MTK_RING_AGE_TIME, y);				\
		mtk_w32(eth, reg_val1, MTK_GLO_MEM_DATA(0));				\
		reg_val1 = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);		\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val1 |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_WRITE);		\
		mtk_w32(eth, reg_val1, MTK_GLO_MEM_CTRL);				\
	} else {									\
		reg_val1 = mtk_r32(eth, MTK_LRO_CTRL_DW1_CFG(x));			\
		reg_val2 = mtk_r32(eth, MTK_LRO_CTRL_DW2_CFG(x));			\
		reg_val1 &= ~MTK_LRO_RING_AGE_TIME_L_MASK;				\
		reg_val2 &= ~MTK_LRO_RING_AGE_TIME_H_MASK;				\
		reg_val1 |= ((y) & 0x3ff) << MTK_LRO_RING_AGE_TIME_L_OFFSET;		\
		reg_val2 |= (((y) >> 10) & 0x03f) <<					\
			     MTK_LRO_RING_AGE_TIME_H_OFFSET;				\
		mtk_w32(eth, reg_val1, MTK_LRO_CTRL_DW1_CFG(x));			\
		mtk_w32(eth, reg_val2, MTK_LRO_CTRL_DW2_CFG(x));			\
	}										\
}

#define SET_PDMA_LRO_BW_THRESHOLD(eth, x)						\
{											\
	u32 reg_val;									\
	if (MTK_HAS_CAPS(eth->soc->caps, MTK_GLO_MEM_ACCESS)) {				\
		return -EINVAL;								\
	} else {									\
		reg_val = mtk_r32(eth, MTK_PDMA_LRO_CTRL_DW2);				\
		reg_val = (x);								\
		mtk_w32(eth, reg_val, MTK_PDMA_LRO_CTRL_DW2);				\
	}										\
}

#define SET_PDMA_RXRING_VALID(eth, x, y)						\
{											\
	u32 reg_val;									\
	if (MTK_HAS_CAPS(eth->soc->caps, MTK_GLO_MEM_ACCESS)) {				\
		reg_val = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);			\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_READ);		\
		mtk_w32(eth, reg_val, MTK_GLO_MEM_CTRL);				\
		reg_val = mtk_r32(eth, MTK_GLO_MEM_DATA(1));				\
		reg_val |= FIELD_PREP(MTK_LRO_DATA_VLD, y);				\
		mtk_w32(eth, reg_val, MTK_GLO_MEM_DATA(1));				\
		reg_val = FIELD_PREP(MTK_GLO_MEM_IDX, MTK_LRO_MEM_IDX);			\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_ADDR, MTK_LRO_MEM_CFG_BASE + x);	\
		reg_val |= FIELD_PREP(MTK_GLO_MEM_CMD, MTK_GLO_MEM_WRITE);		\
		mtk_w32(eth, reg_val, MTK_GLO_MEM_CTRL);				\
	} else {									\
		reg_val = mtk_r32(eth, MTK_LRO_CTRL_DW2_CFG(x));			\
		reg_val &= ~(0x1 << MTK_LRO_RING_RX_PORT_VLD_OFFSET);			\
		reg_val |= ((y) & 0x1) << MTK_LRO_RING_RX_PORT_VLD_OFFSET;		\
		mtk_w32(eth, reg_val, MTK_LRO_CTRL_DW2_CFG(x));				\
	}										\
}

struct mtk_hwlro_alt_v1_info0 {
	u32 dtp : 16;
	u32 stp : 16;
};

struct mtk_hwlro_alt_v1_info1 {
	u32 sip0 : 32;
};

struct mtk_hwlro_alt_v1_info2 {
	u32 sip1 : 32;
};

struct mtk_hwlro_alt_v1_info3 {
	u32 sip2 : 32;
};

struct mtk_hwlro_alt_v1_info4 {
	u32 sip3 : 32;
};

struct mtk_hwlro_alt_v1_info5 {
	u32 vlan_vid0 : 32;
};

struct mtk_hwlro_alt_v1_info6 {
	u32 vlan_vid1 : 16;
	u32 vlan_vid_vld : 4;
	u32 cnt : 12;
};

struct mtk_hwlro_alt_v1_info7 {
	u32 dw_len : 32;
};

struct mtk_hwlro_alt_v1_info8 {
	u32 dip_id : 2;
	u32 ipv6 : 1;
	u32 ipv4 : 1;
	u32 resv : 27;
	u32 valid : 1;
};

struct mtk_hwlro_alt_v1 {
	struct mtk_hwlro_alt_v1_info0 alt_info0;
	struct mtk_hwlro_alt_v1_info1 alt_info1;
	struct mtk_hwlro_alt_v1_info2 alt_info2;
	struct mtk_hwlro_alt_v1_info3 alt_info3;
	struct mtk_hwlro_alt_v1_info4 alt_info4;
	struct mtk_hwlro_alt_v1_info5 alt_info5;
	struct mtk_hwlro_alt_v1_info6 alt_info6;
	struct mtk_hwlro_alt_v1_info7 alt_info7;
	struct mtk_hwlro_alt_v1_info8 alt_info8;
};

struct mtk_hwlro_alt_v2_info0 {
	u32 v2_id_h:3;
	u32 v1_id:12;
	u32 v0_id:12;
	u32 v3_valid:1;
	u32 v2_valid:1;
	u32 v1_valid:1;
	u32 v0_valid:1;
	u32 valid:1;
};

struct mtk_hwlro_alt_v2_info1 {
	u32 sip3_h:9;
	u32 v6_valid:1;
	u32 v4_valid:1;
	u32 v3_id:12;
	u32 v2_id_l:9;
};

struct mtk_hwlro_alt_v2_info2 {
	u32 sip2_h:9;
	u32 sip3_l:23;
};

struct mtk_hwlro_alt_v2_info3 {
	u32 sip1_h:9;
	u32 sip2_l:23;
};

struct mtk_hwlro_alt_v2_info4 {
	u32 sip0_h:9;
	u32 sip1_l:23;
};

struct mtk_hwlro_alt_v2_info5 {
	u32 dip3_h:9;
	u32 sip0_l:23;
};

struct mtk_hwlro_alt_v2_info6 {
	u32 dip2_h:9;
	u32 dip3_l:23;
};

struct mtk_hwlro_alt_v2_info7 {
	u32 dip1_h:9;
	u32 dip2_l:23;
};

struct mtk_hwlro_alt_v2_info8 {
	u32 dip0_h:9;
	u32 dip1_l:23;
};

struct mtk_hwlro_alt_v2_info9 {
	u32 sp_h:9;
	u32 dip0_l:23;
};

struct mtk_hwlro_alt_v2_info10 {
	u32 resv:9;
	u32 dp:16;
	u32 sp_l:7;
};

struct mtk_hwlro_alt_v2 {
	struct mtk_hwlro_alt_v2_info0 alt_info0;
	struct mtk_hwlro_alt_v2_info1 alt_info1;
	struct mtk_hwlro_alt_v2_info2 alt_info2;
	struct mtk_hwlro_alt_v2_info3 alt_info3;
	struct mtk_hwlro_alt_v2_info4 alt_info4;
	struct mtk_hwlro_alt_v2_info5 alt_info5;
	struct mtk_hwlro_alt_v2_info6 alt_info6;
	struct mtk_hwlro_alt_v2_info7 alt_info7;
	struct mtk_hwlro_alt_v2_info8 alt_info8;
	struct mtk_hwlro_alt_v2_info9 alt_info9;
	struct mtk_hwlro_alt_v2_info10 alt_info10;
};

struct mtk_esw_reg {
	unsigned int off;
	unsigned int val;
};

struct mtk_mii_ioctl_data {
	u16 phy_id;
	u16 reg_num;
	unsigned int val_in;
	unsigned int val_out;
};

struct mtk_hwlro_stats {
	u32 agg_num_cnt[4][MTK_HW_LRO_MAX_AGG_CNT + 1];
	u32 agg_size_cnt[4][16];
	u32 tot_agg_cnt[4];
	u32 tot_flush_cnt[4];
	u32 agg_flush_cnt[4];
	u32 age_flush_cnt[4];
	u32 seq_flush_cnt[4];
	u32 timestamp_flush_cnt[4];
	u32 norule_flush_cnt[4];
	u32 ebl;
};

struct mtk_mt7530_switch {
	void __iomem	*mmio_base;
	bool		exist;
};

struct mtk_qdma_ctx {
	struct mtk_eth	*eth;
	long		id;
};

struct mtk_gdm_hw_stats {
	u64 tx_packets;
	u64 tx_bytes;
	u64 tx_skip;
	u64 tx_collisions;
	u64 tx_overflow;
	u64 tx_flow_control;
	u64 tx_priority_flow_control;
	u64 rx_packets;
	u64 rx_bytes;
	u64 rx_overflow;
	u64 rx_fcs_errors;
	u64 rx_short_errors;
	u64 rx_long_errors;
	u64 rx_checksum_errors;
	u64 rx_flow_control;
	u64 rx_vid_drop;
	u64 rx_priority_flow_control;
};

struct mtk_gmac_hw_stats {
	u64 tx_uc_packets;
	u64 tx_uc_bytes;
	u64 tx_mc_packets;
	u64 tx_mc_bytes;
	u64 tx_bc_packets;
	u64 tx_bc_bytes;
	u64 rx_uc_packets;
	u64 rx_uc_bytes;
	u64 rx_mc_packets;
	u64 rx_mc_bytes;
	u64 rx_bc_packets;
	u64 rx_bc_bytes;
};

struct mtk_xmac_hw_stats {
	u64 tx_packets;
	u64 tx_bytes;
	u64 tx_eth_packets;
	u64 tx_pause_packets;
	u64 tx_uc_packets;
	u64 tx_uc_bytes;
	u64 tx_mc_packets;
	u64 tx_mc_bytes;
	u64 tx_bc_packets;
	u64 tx_bc_bytes;
	u64 rx_packets;
	u64 rx_bytes;
	u64 rx_eth_packets;
	u64 rx_pause_packets;
	u64 rx_lenerr_packets;
	u64 rx_crcerr_packets;
	u64 rx_runt_packets;
	u64 rx_uc_packets;
	u64 rx_uc_bytes;
	u64 rx_mc_packets;
	u64 rx_mc_bytes;
	u64 rx_bc_packets;
	u64 rx_bc_bytes;
	u64 rx_uc_drop;
	u64 rx_mc_drop;
	u64 rx_bc_drop;
	u64 rx_all_drop;
};

struct mtk_eth_debugfs {
	struct dentry			*root;
	struct proc_dir_entry		*procfs_root;
	struct mtk_hwlro_stats		hwlro_stats;
	struct mtk_mt7530_switch	mt7530;
	struct mtk_qdma_ctx		qdma_sched[4];
	struct mtk_qdma_ctx		qdma_queue[128];
};

typedef int (*mtk_hwlro_dbg_func) (struct mtk_eth *eth, int par);

extern int _mtk_mdio_write_c22(struct mtk_eth *eth, u32 phy_addr, u32 phy_reg,
			       u32 write_data);
extern int _mtk_mdio_write_c45(struct mtk_eth *eth, u32 phy_addr,
			       u32 devad, u32 phy_reg, u32 write_data);
extern int _mtk_mdio_read_c22(struct mtk_eth *eth, u32 phy_addr, u32 phy_reg);
extern int _mtk_mdio_read_c45(struct mtk_eth *eth, u32 phy_addr,
			      u32 devad, u32 phy_reg);
extern void mtk_switch_w32(struct mtk_eth *eth, u32 val, unsigned int reg);
extern u32 mtk_switch_r32(struct mtk_eth *eth, unsigned int reg);

void mtk_mac_mib_update(struct mtk_mac *mac, struct mtk_hw_stats *prev,
			struct mtk_hw_stats *cur);
void mtk_xfi_mib_update(struct mtk_mac *mac);

void mtk_eth_debugfs_hwlro_stats_update(struct mtk_eth *eth, u32 ring_no,
					struct mtk_rx_dma_v2 *rxd);
void mtk_eth_debugfs_hwlro_flush_stats_update(struct mtk_eth *eth, u32 ring_no,
					      struct mtk_rx_dma_v2 *rxd);

int mtk_eth_debugfs_priv_ioctl(struct net_device *dev, struct ifreq *ifr, int cmd);

int mtk_eth_debugfs_init(struct mtk_eth *eth);
void mtk_eth_debugfs_exit(struct mtk_eth *eth);

#endif /* MTK_ETH_DBG_H */
