/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Driver for Aeonsemi PHY
 *
 * Author: aeonsemi
 *
 * Copyright (C) 2024 Aeonsemi, Inc.
 */
#ifndef _AS2XXXX_DEBUGFS_H_
#define _AS2XXXX_DEBUGFS_H_

/******************************************************************************
 * MISC Macros
 *****************************************************************************/
#define PRINT_CHUNK 256
#define CHAN_NUM 4

/******************************************************************************
 * Common Structure
 *****************************************************************************/
struct downshift_cfg {
	u8 enable;
	u8 retry_limit;
};

struct an_mdi_cfg {
	u8 top_spd;
	u8 eee_spd;
	u8 fr_spd;
	u8 thp_byp;
	u8 port_type;
	u8 ms_en;
	u8 ms_config;
	u8 nstd_pbo;
	struct downshift_cfg smt_spd;
	u8 trd_ovrd;
	u8 trd_swap;
	u8 cfr;
};

struct irq_stats {
	u8 tm_done : 1;
	u8 tm_alarm : 1;
	u8 wol_sts : 1;
	u8 link_sts : 1;
	u8 reserved2 : 1;
	u8 reserved3 : 1;
	u8 reserved4 : 1;
	u8 reserved5 : 1;
};

int as2xxxx_debugfs_init(struct phy_device *phydev);
void as2xxxx_debugfs_remove(struct phy_device *phydev);

#endif
