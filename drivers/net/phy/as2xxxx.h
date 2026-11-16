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

#include <linux/list.h>
#include <linux/mii_timestamper.h>
#include <linux/mutex.h>
#include <linux/ptp_clock_kernel.h>
#include <linux/skbuff.h>
#include <linux/workqueue.h>

#include "./as2xxxx_phy_api/as2xxxx_debugfs.h"

#define AS2XXXX_DRV_VERSION	"v1.1.0"

#define AS2XXXX_STAT_CNT	16

/* One PTP hardware clock per MDIO bus, shared by every AS22xxx PHY on
 * that bus. Only the "chosen" PHY actually talks to the timer.
 */
struct as22xxx_clock {
	/* keeps the instance in the 'aeon_ptp_clocks' list */
	struct list_head list;
	/* we create one clock instance per MII bus */
	struct mii_bus *bus;
	/* our advertised capabilities */
	struct ptp_clock_info caps;
	/* protects the two fields below from concurrent access */
	struct mutex clock_lock;
	/* the one PHY from which we shall read */
	struct as2xxxx_priv *chosen;
	/* reference to our PTP hardware clock */
	struct ptp_clock *ptp_clock;
};

struct as2xxxx_priv {
	bool parity_status;
	/* Protect concurrent IPC access */
	struct mutex ipc_lock;
	/* Per-PHY IPC command counter for parity tracking */
	unsigned int ipc_cmd_num;
	int tm_100bt_adj_add;
	struct dentry *debugfs_root;
	struct an_mdi_cfg mdi_cfg;
	u64 stats[AS2XXXX_STAT_CNT];

	/* PTP hardware clock shared by all the PHYs on this MDIO bus */
	struct as22xxx_clock *clock;
	struct phy_device *phydev;

	/* Timestamping ops handed to the PHY core via phydev->mii_ts. The
	 * rxtstamp/txtstamp/hwtstamp/ts_info callbacks all get this back
	 * with container_of().
	 */
	struct mii_timestamper mii_ts;

	int hwts_tx_en;
	int hwts_rx_en;
	int layer;
	int version;

	/* rxtstamp()/txtstamp() run in softirq/BH-disabled context (NAPI
	 * RX, qdisc xmit), where the PTP IPC commands (aeon_ipc_ptp_*(),
	 * which sleep on ipc_lock/capture_lock below) can't safely be
	 * issued. The skb is queued here and the actual capture is done
	 * later by {tx,rx}_ts_work, which run in process context.
	 *
	 * These must be queues, not single slots. The hardware keeps one
	 * timestamp FIFO entry per PTP event packet, and the work pops one
	 * entry per queued skb. A single slot overwritten while the work is
	 * still busy with an earlier (slow, IPC-bound) read would free that
	 * skb but leave its FIFO entry behind, so every later timestamp is
	 * taken from the previous packet. sk_buff_head's own irqsave lock
	 * makes these safe to feed from softirq context.
	 */
	struct sk_buff_head tx_queue;
	struct work_struct tx_ts_work;
	struct sk_buff_head rx_queue;
	struct work_struct rx_ts_work;

	/* aeon_ipc_dbg_ptp_cmd() holds this across each whole PTP dbg_ifc
	 * command (DBGCMD/WBUF/POLL/RBUF). ipc_lock above only serializes
	 * one IPC message at a time, not that whole multi-message sequence,
	 * and interleaving two of those would corrupt firmware's single
	 * shared dbg_ifc command buffer.
	 */
	struct mutex capture_lock;
};

struct aeon_ipc_timing {
	u64 msgs;	/* commands written to VEND1_IPC_CMD */
	u64 sleep_ns;	/* fixed usleep_range() after each command */
	u64 poll_ns;	/* waiting for the status handshake */
	u64 smsgs;	/* aeon_ipc_send_msg() calls */
	u64 msg_ns;	/* total time inside those */
	u64 cmds;	/* PTP dbg_ifc commands (DBGCMD..RBUF) */
	u64 cmd_ns;	/* total time inside those */
	u64 cmd_max_ns;
	u64 lock_ns;	/* waiting for priv->capture_lock */
	u64 polls;	/* POLL iterations inside those */
	unsigned long next_report;
};

int aeon_cl45_read(struct phy_device *phydev, int dev_addr,
		   unsigned int phy_reg);
void aeon_cl45_write(struct phy_device *phydev, int dev_addr,
		     unsigned int phy_reg, unsigned short phy_data);

#endif
