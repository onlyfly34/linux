/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Driver for Aeonsemi PHY
 *
 * Author: aeonsemi
 *
 * Copyright (C) 2024 Aeonsemi, Inc.
 */
#ifndef _AS2XXXX_H_
#define _AS2XXXX_H_

#include "./as2xxxx_phy_api/as2xxxx_debugfs.h"

struct as2xxxx_priv {
	bool parity_status;
	/* Protect concurrent IPC access */
	struct mutex ipc_lock;
	/* Per-PHY IPC command counter for parity tracking */
	unsigned int ipc_cmd_num;
	int tm_100bt_adj_add;
	struct an_mdi_cfg mdi_cfg;
	struct dentry *debugfs_root;
};

int aeon_cl45_read(struct phy_device *phydev, int dev_addr,
		   unsigned int phy_reg);
void aeon_cl45_write(struct phy_device *phydev, int dev_addr,
		     unsigned int phy_reg, unsigned short phy_data);

#endif
