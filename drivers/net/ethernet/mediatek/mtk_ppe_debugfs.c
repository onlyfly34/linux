// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2020 Felix Fietkau <nbd@nbd.name> */

#include <linux/kernel.h>
#include <linux/debugfs.h>
#include <linux/inet.h>

#include <net/ipv6.h>
#include <net/netfilter/nf_flow_table.h>

#include "mtk_eth_soc.h"
#include "mtk_ppe_regs.h"

struct mtk_flow_addr_info
{
	void *src, *dest;
	u16 *src_port, *dest_port;
	bool ipv6;
};

static const char *mtk_foe_entry_state_str(int state)
{
	static const char * const state_str[] = {
		[MTK_FOE_STATE_INVALID] = "INV",
		[MTK_FOE_STATE_UNBIND] = "UNB",
		[MTK_FOE_STATE_BIND] = "BND",
		[MTK_FOE_STATE_FIN] = "FIN",
	};

	if (state >= ARRAY_SIZE(state_str) || !state_str[state])
		return "UNK";

	return state_str[state];
}

static const char *mtk_foe_pkt_type_str(int type, struct mtk_ppe *ppe)
{
	static const char * type_str[] = {
		[MTK_PPE_PKT_TYPE_IPV4_HNAPT] = "IPv4 5T",
		[MTK_PPE_PKT_TYPE_IPV4_ROUTE] = "IPv4 3T",
		[MTK_PPE_PKT_TYPE_IPV4_DSLITE] = "DS-LITE",
		[MTK_PPE_PKT_TYPE_IPV6_ROUTE_3T] = "IPv6 3T",
		[MTK_PPE_PKT_TYPE_IPV6_ROUTE_5T] = "IPv6 5T",
		[MTK_PPE_PKT_TYPE_IPV6_6RD] = "6RD",
	};

	if (mtk_is_xlat464_enabled()) {
		type_str[MTK_PPE_PKT_TYPE_IPV4_DSLITE] = "464XLAT 46";
		type_str[MTK_PPE_PKT_TYPE_IPV6_6RD] = "464XLAT 64";
	}

	if (type >= ARRAY_SIZE(type_str) || !type_str[type])
		return "UNKNOWN";

	return type_str[type];
}

static void
mtk_print_addr(struct seq_file *m, u32 *addr, bool ipv6)
{
	__be32 n_addr[IPV6_ADDR_WORDS];

	if (!ipv6) {
		seq_printf(m, "%pI4h", addr);
		return;
	}

	ipv6_addr_cpu_to_be32(n_addr, addr);
	seq_printf(m, "%pI6", n_addr);
}

static void
mtk_print_addr_info(struct seq_file *m, struct mtk_flow_addr_info *ai)
{
	mtk_print_addr(m, ai->src, ai->ipv6);
	if (ai->src_port)
		seq_printf(m, ":%d", *ai->src_port);
	seq_printf(m, "->");
	mtk_print_addr(m, ai->dest, ai->ipv6);
	if (ai->dest_port)
		seq_printf(m, ":%d", *ai->dest_port);
}

static int
mtk_ppe_debugfs_foe_show(struct seq_file *m, void *private, bool bind)
{
	struct mtk_ppe *ppe = m->private;
	int i;

	for (i = 0; i < MTK_PPE_ENTRIES; i++) {
		struct mtk_foe_entry *entry = mtk_foe_get_entry(ppe, i);
		struct mtk_foe_mac_info *l2;
		struct mtk_flow_addr_info ai = {};
		struct mtk_foe_accounting *acct;
		unsigned char h_source[ETH_ALEN];
		unsigned char h_dest[ETH_ALEN];
		int type, state;
		u32 ib2;


		state = FIELD_GET(MTK_FOE_IB1_STATE, entry->ib1);
		if (!state)
			continue;

		if (bind && state != MTK_FOE_STATE_BIND)
			continue;

		acct = mtk_ppe_mib_entry_read(ppe, i);

		type = mtk_get_ib1_pkt_type(ppe->eth, entry->ib1);
		seq_printf(m, "%05x %s %7s", i,
			   mtk_foe_entry_state_str(state),
			   mtk_foe_pkt_type_str(type, ppe));

		switch (type) {
		case MTK_PPE_PKT_TYPE_IPV4_HNAPT:
		case MTK_PPE_PKT_TYPE_IPV4_DSLITE:
			ai.src_port = &entry->ipv4.orig.src_port;
			ai.dest_port = &entry->ipv4.orig.dest_port;
			fallthrough;
		case MTK_PPE_PKT_TYPE_IPV4_ROUTE:
			ai.src = &entry->ipv4.orig.src_ip;
			ai.dest = &entry->ipv4.orig.dest_ip;
			break;
		case MTK_PPE_PKT_TYPE_IPV6_ROUTE_5T:
		case MTK_PPE_PKT_TYPE_IPV6_6RD:
			ai.src_port = &entry->ipv6.src_port;
			ai.dest_port = &entry->ipv6.dest_port;
			fallthrough;
		case MTK_PPE_PKT_TYPE_IPV6_ROUTE_3T:
			ai.src = &entry->ipv6.src_ip;
			ai.dest = &entry->ipv6.dest_ip;
			ai.ipv6 = true;
			break;
		}

		seq_printf(m, " ppe=%d", ppe->index);

		seq_printf(m, " orig=");
		mtk_print_addr_info(m, &ai);

		switch (type) {
		case MTK_PPE_PKT_TYPE_IPV4_HNAPT:
			ai.src_port = &entry->ipv4.new.src_port;
			ai.dest_port = &entry->ipv4.new.dest_port;
			fallthrough;
		case MTK_PPE_PKT_TYPE_IPV4_ROUTE:
			ai.src = &entry->ipv4.new.src_ip;
			ai.dest = &entry->ipv4.new.dest_ip;
			seq_printf(m, " new=");
			mtk_print_addr_info(m, &ai);
			break;
		case MTK_PPE_PKT_TYPE_IPV4_DSLITE:
			ai.src = &entry->dslite.tunnel_src_ip;
			ai.dest = &entry->dslite.tunnel_dest_ip;
			ai.ipv6 = true;
			seq_printf(m, " ipv6=");
			mtk_print_addr_info(m, &ai);
			break;
		case MTK_PPE_PKT_TYPE_IPV6_6RD:
			ai.src = &entry->ipv6_6rd.tunnel_src_ip;
			ai.dest = &entry->ipv6_6rd.tunnel_dest_ip;
			ai.src_port = &entry->ipv6_6rd.src_port;
			ai.dest_port = &entry->ipv6_6rd.dest_port;
			ai.ipv6 = false;
			seq_printf(m, " ipv4=");
			mtk_print_addr_info(m, &ai);
			break;
		}

		if (type >= MTK_PPE_PKT_TYPE_IPV4_DSLITE) {
			l2 = &entry->ipv6.l2;
			ib2 = entry->ipv6.ib2;
		} else {
			l2 = &entry->ipv4.l2;
			ib2 = entry->ipv4.ib2;
		}

		*((__be32 *)h_source) = htonl(l2->src_mac_hi);
		*((__be16 *)&h_source[4]) = htons(l2->src_mac_lo);
		*((__be32 *)h_dest) = htonl(l2->dest_mac_hi);
		*((__be16 *)&h_dest[4]) = htons(l2->dest_mac_lo);

		seq_printf(m, " eth=%pM->%pM etype=%04x"
			      " vlan=%d,%d ib1=%08x ib2=%08x"
			      " packets=%llu bytes=%llu\n",
			   h_source, h_dest, ntohs(l2->etype),
			   l2->vlan1, l2->vlan2, entry->ib1, ib2,
			   acct ? acct->packets : 0, acct ? acct->bytes : 0);
	}

	return 0;
}

static int
mtk_ppe_debugfs_foe_all_show(struct seq_file *m, void *private)
{
	return mtk_ppe_debugfs_foe_show(m, private, false);
}
DEFINE_SHOW_ATTRIBUTE(mtk_ppe_debugfs_foe_all);

static int
mtk_ppe_debugfs_foe_bind_show(struct seq_file *m, void *private)
{
	return mtk_ppe_debugfs_foe_show(m, private, true);
}
DEFINE_SHOW_ATTRIBUTE(mtk_ppe_debugfs_foe_bind);

int mtk_ppe_debugfs_init(struct mtk_ppe *ppe, int index)
{
	struct dentry *root;

	snprintf(ppe->dirname, sizeof(ppe->dirname), "ppe%d", index);

	root = debugfs_create_dir(ppe->dirname, NULL);
	debugfs_create_file("entries", S_IRUGO, root, ppe, &mtk_ppe_debugfs_foe_all_fops);
	debugfs_create_file("bind", S_IRUGO, root, ppe, &mtk_ppe_debugfs_foe_bind_fops);

	return 0;
}

static int
mtk_ppe_internal_debugfs_read_dscp(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;

	if (eth->dscp_toggle == 0)
		pr_info("Keep DSCP mode is disabled now!\n");
	else if (eth->dscp_toggle == 1)
		pr_info("Keep DSCP mode is enabled now!\n");

	return 0;
}

static int mtk_ppe_internal_debugfs_open_dscp(struct inode *inode, struct file *file)
{
	return single_open(file, mtk_ppe_internal_debugfs_read_dscp,
			   inode->i_private);
}

static ssize_t
mtk_ppe_internal_debugfs_write_dscp(struct file *file, const char __user *buffer,
				    size_t count, loff_t *data)
{
	struct seq_file *m = file->private_data;
	struct mtk_eth *eth = m->private;
	char buf[8];
	int len = count;

	if ((len > 8) || copy_from_user(buf, buffer, len))
		return -EFAULT;

	if (buf[0] == '0') {
		pr_info("Keep DSCP mode is going to be disabled !\n");
		eth->dscp_toggle = 0;
	} else if (buf[0] == '1') {
		pr_info("Keep DSCP mode is going to be enabled !\n");
		eth->dscp_toggle = 1;
	}

	return len;
}

static const struct file_operations mtk_ppe_internal_debugfs_dscp_fops = {
	.open = mtk_ppe_internal_debugfs_open_dscp,
	.read = seq_read,
	.llseek = seq_lseek,
	.write = mtk_ppe_internal_debugfs_write_dscp,
	.release = single_release,
};

static int
mtk_ppe_internal_debugfs_read_qos(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;

	if (eth->qos_toggle == 0)
		pr_info("HQoS is disabled now!\n");
	else if (eth->qos_toggle == 1)
		pr_info("HQoS is enabled now!\n");
	else if (eth->qos_toggle == 2)
		pr_info("Per-port-per-queue mode is enabled!\n");
	else if (eth->qos_toggle == 3)
		pr_info("Adaptive Per-port-per-queue mode is enabled!\n");

	return 0;
}

static int mtk_ppe_internal_debugfs_open_qos(struct inode *inode, struct file *file)
{
	return single_open(file, mtk_ppe_internal_debugfs_read_qos,
			   inode->i_private);
}

static ssize_t
mtk_ppe_internal_debugfs_write_qos(struct file *file, const char __user *buffer,
				   size_t count, loff_t *data)
{
	struct seq_file *m = file->private_data;
	struct mtk_eth *eth = m->private;
	char buf[8];
	int len = count;

	if ((len > 8) || copy_from_user(buf, buffer, len))
		return -EFAULT;

	if (buf[0] == '0') {
		pr_info("HQoS is going to be disabled !\n");
		eth->qos_toggle = 0;
	} else if (buf[0] == '1') {
		pr_info("HQoS mode is going to be enabled !\n");
		eth->qos_toggle = 1;
	} else if (buf[0] == '2') {
		pr_info("Per-port-per-queue mode is going to be enabled !\n");
		pr_info("PPPQ use qid 3~14 (scheduler 0).\n");
		eth->qos_toggle = 2;
	} else if (buf[0] == '3') {
		pr_info("Adaptive Per-port-per-queue mode is going to be enabled !\n");
		pr_info("PPPQ use qid 3~14 (scheduler 0).\n");
		eth->qos_toggle = 3;
		eth->qdma_shaper.threshold = 6000;
	}

	return len;
}

static const struct file_operations mtk_ppe_internal_debugfs_qos_fops = {
	.open = mtk_ppe_internal_debugfs_open_qos,
	.read = seq_read,
	.llseek = seq_lseek,
	.write = mtk_ppe_internal_debugfs_write_qos,
	.release = single_release,
};

static int
mtk_ppe_internal_debugfs_show_l4s(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;

	if (eth->l4s_toggle == 0)
		pr_info("L4S is disabled now!\n");
	else if (eth->l4s_toggle == 1)
		pr_info("L4S is enabled now!\n");

	return 0;
}

static int
mtk_ppe_internal_debugfs_open_l4s(struct inode *inode, struct file *file)
{
	return single_open(file, mtk_ppe_internal_debugfs_show_l4s,
			   inode->i_private);
}

static ssize_t
mtk_ppe_internal_debugfs_write_l4s(struct file *file, const char __user *buffer,
				       size_t count, loff_t *data)
{
	struct seq_file *m = file->private_data;
	struct mtk_eth *eth = (struct mtk_eth *)m->private;
	struct mtk_mac *target_mac;
	u32 gdm_config, val;
	char buf[8];
	int len = count;
	int i, ppe_num;

	if ((len > 8) || copy_from_user(buf, buffer, len))
		return -EFAULT;

	if (buf[0] == '0') {
		pr_info("L4S is going to be disabled !\n");
		eth->l4s_toggle = 0;
	} else if (buf[0] == '1') {
		pr_info("L4S is going to be enabled !\n");
		eth->l4s_toggle = 1;
	} else {
		pr_warn("The input l4s_toggle is invalid, "
			"it should be 0 or 1.\n");
		return -EINVAL;
	}

	ppe_num = eth->soc->ppe_num;

	for (i = 0; i < MTK_MAX_DEVS; i++) {
		if (!eth->netdev[i])
			continue;

		target_mac = netdev_priv(eth->netdev[i]);
		val = mtk_r32(eth, MTK_GDMA_FWD_CFG(i));
		/* default setup the forward port to send frame to PDMA */
		val &= ~0xffff;

		if (!eth->soc->offload_version)
			gdm_config = MTK_GDMA_TO_PDMA;
		else if (ppe_num >= 3 && target_mac->id == 2)
			gdm_config = eth->soc->reg_map->gdma_to_ppe[2];
		else if (ppe_num >= 2 && target_mac->id == 1)
			gdm_config = eth->soc->reg_map->gdma_to_ppe[1];
		else
			gdm_config = eth->soc->reg_map->gdma_to_ppe[0];

		if (eth->l4s_toggle)
			gdm_config = MTK_GDMA_TO_TDMA;

		val |= gdm_config;
		mtk_w32(eth, val, MTK_GDMA_FWD_CFG(i));
	}

	return count;
}

static const struct file_operations mtk_ppe_internal_debugfs_l4s_fops = {
	.open = mtk_ppe_internal_debugfs_open_l4s,
	.read = seq_read,
	.write = mtk_ppe_internal_debugfs_write_l4s,
	.llseek = seq_lseek,
	.release = single_release,
};

static const char * const mtk_ppe_hash_mode_str[] = {
	[MTK_PPE_HASH_DBG_NORMAL]   = "Normal",
	[MTK_PPE_HASH_DBG_SPORT]    = "Source port[15:0]",
	[MTK_PPE_HASH_DBG_IP4_SIP]  = "IPv4 source IP[15:0]",
	[MTK_PPE_HASH_DBG_IP6_SIP]  = "IPv6 source IP[15:0]",
	[MTK_PPE_HASH_DBG_DPORT]    = "Destination port[15:0]",
	[MTK_PPE_HASH_DBG_IP4_DIP]  = "IPv4 destination IP[15:0]",
	[MTK_PPE_HASH_DBG_IP6_DIP]  = "IPv6 destination IP[15:0]",
};

static int
mtk_ppe_internal_debugfs_show_hash(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;
	u8 mode = eth->ppe[0] ? eth->ppe[0]->hash_mode : 0;
	unsigned int i;

	seq_printf(m, "PPE hash mode = %d (%s)\n", mode,
		   mtk_ppe_hash_mode_str[mode]);
	seq_puts(m, "[hash mode]\n");
	for (i = 0; i < ARRAY_SIZE(mtk_ppe_hash_mode_str); i++)
		seq_printf(m, "\t%u\t%s\n", i, mtk_ppe_hash_mode_str[i]);

	return 0;
}

static int
mtk_ppe_internal_debugfs_open_hash(struct inode *inode, struct file *file)
{
	return single_open(file, mtk_ppe_internal_debugfs_show_hash,
			   inode->i_private);
}

static ssize_t
mtk_ppe_internal_debugfs_write_hash(struct file *file, const char __user *buffer,
				    size_t count, loff_t *data)
{
	struct seq_file *m = file->private_data;
	struct mtk_eth *eth = m->private;
	char buf[8] = {0};
	u32 mode;
	int i;

	if (count >= sizeof(buf) || copy_from_user(buf, buffer, count))
		return -EFAULT;

	if (kstrtouint(buf, 0, &mode))
		return -EINVAL;

	if (mode >= MTK_PPE_HASH_DBG_MAX) {
		pr_err("Invalid hash mode %u\n", mode);
		mtk_ppe_internal_debugfs_show_hash(m, NULL);
		return -EINVAL;
	}

	for (i = 0; i < eth->soc->ppe_num; i++) {
		if (!eth->ppe[i])
			continue;

		eth->ppe[i]->hash_mode = mode;
		ppe_m32(eth->ppe[i], MTK_PPE_TB_CFG, MTK_PPE_TB_CFG_HASH_DBG,
			FIELD_PREP(MTK_PPE_TB_CFG_HASH_DBG, mode));
	}

	/* flush all offloaded flows so they are re-learned under the new mode */
	nf_flow_table_cleanup(NULL);

	pr_info("PPE hash mode set to %u (%s)\n", mode,
		mtk_ppe_hash_mode_str[mode]);

	return count;
}

static const struct file_operations mtk_ppe_internal_debugfs_hash_fops = {
	.open = mtk_ppe_internal_debugfs_open_hash,
	.read = seq_read,
	.write = mtk_ppe_internal_debugfs_write_hash,
	.llseek = seq_lseek,
	.release = single_release,
};

static int
mtk_ppe_internal_debugfs_foe_all_show(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;
	void *backup;
	int i;

	backup = m->private;
	for (i = 0; i < eth->soc->ppe_num; i++) {
		if (!eth->ppe[i])
			continue;

		m->private = eth->ppe[i];
		mtk_ppe_debugfs_foe_show(m, private, false);
	}
	m->private = backup;

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mtk_ppe_internal_debugfs_foe_all);

static int
mtk_ppe_internal_debugfs_foe_bind_show(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;
	void *backup;
	int i;

	backup = m->private;
	for (i = 0; i < eth->soc->ppe_num; i++) {
		if (!eth->ppe[i])
			continue;

		m->private = eth->ppe[i];
		mtk_ppe_debugfs_foe_show(m, private, true);
	}
	m->private = backup;

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mtk_ppe_internal_debugfs_foe_bind);

static int mtk_ppe_internal_debugfs_read_464xlat(struct seq_file *m, void *private)
{
	struct mtk_eth *eth = m->private;

	if (!eth->xlat464)
		return -EINVAL;

	if (mtk_is_xlat464_enabled())
		seq_printf(m, "464xlat acceleration is enabled with prefix = %pI6\n",
			   &eth->xlat464->prefix);
	else
		seq_puts(m, "464xlat acceleration is disabled\n");

	return 0;
}

static int mtk_ppe_internal_debugfs_open_464xlat(struct inode *inode, struct file *file)
{
	return single_open(file, mtk_ppe_internal_debugfs_read_464xlat,
			   inode->i_private);
}

static ssize_t mtk_ppe_internal_debugfs_write_464xlat(struct file *file,
						      const char __user *buf,
						      size_t length, loff_t *offset)
{
	u32 mask = MTK_PPE_GLO_CFG_TSID_EN | MTK_PPE_GLO_CFG_NEW_IPV4_ID_INC_EN;
	struct seq_file *m = file->private_data;
	struct mtk_eth *eth = m->private;
	char addr[INET6_ADDRSTRLEN];
	char line[64] = {0};
	int enable, ret, i;

	if (!eth->xlat464)
		return -EINVAL;

	if (length >= sizeof(line))
		return -EINVAL;

	if (copy_from_user(line, buf, length))
		return -EFAULT;

	line[length] = '\0';

	ret = sscanf(line, "%1d %45s", &enable, addr);
	if (ret < 1)
		return -EINVAL;

	if (enable) {
		if (ret != 2)
			return -EINVAL;

		if (!in6_pton(addr, -1, (u8 *)&eth->xlat464->prefix, -1, NULL))
			return -EINVAL;
	}

	for (i = 0; i < eth->soc->ppe_num; i++) {
		if (!eth->ppe[i])
			continue;

		ppe_m32(eth->ppe[i], MTK_PPE_FLOW_CFG, MTK_PPE_FLOW_CFG_464XLAT,
			enable ? MTK_PPE_FLOW_CFG_464XLAT : 0);

		ppe_m32(eth->ppe[i], MTK_PPE_GLO_CFG, mask, enable ? mask : 0);
	}

	if (enable)
		static_branch_enable(&mtk_xlat464_enabled);
	else
		static_branch_disable(&mtk_xlat464_enabled);

	return length;
}

static const struct file_operations mtk_ppe_internal_debugfs_464xlat_fops = {
	.open = mtk_ppe_internal_debugfs_open_464xlat,
	.read = seq_read,
	.llseek = seq_lseek,
	.write = mtk_ppe_internal_debugfs_write_464xlat,
	.release = single_release,
};

int mtk_ppe_internal_debugfs_init(struct mtk_eth *eth)
{
	struct dentry *root;
	char name[16], name_symlink[48];
	long i;
	int ret = 0;

	root = debugfs_create_dir("mtk_ppe", NULL);
	if (!root)
		return -ENOMEM;

	debugfs_create_file("entries", S_IRUGO, root, eth,
			    &mtk_ppe_internal_debugfs_foe_all_fops);
	debugfs_create_file("bind", S_IRUGO, root, eth,
			    &mtk_ppe_internal_debugfs_foe_bind_fops);
	debugfs_create_file("dscp_toggle", S_IRUGO, root, eth,
			    &mtk_ppe_internal_debugfs_dscp_fops);
	debugfs_create_file("qos_toggle", S_IRUGO, root, eth,
			    &mtk_ppe_internal_debugfs_qos_fops);
	if (mtk_is_netsys_v2_or_greater(eth))
		debugfs_create_file("hash_mode", S_IRUGO, root, eth,
				    &mtk_ppe_internal_debugfs_hash_fops);
	/* only mt7988 can support l4s through tops */
	if (eth->soc->caps == MT7988_CAPS)
		debugfs_create_file("l4s_toggle", S_IRUGO, root, eth,
				    &mtk_ppe_internal_debugfs_l4s_fops);

	for (i = 0; i < (mtk_is_netsys_v2_or_greater(eth) ? 4 : 2); i++) {
		ret = snprintf(name, sizeof(name), "qdma_sch%ld", i);
		if (ret != strlen(name)) {
			ret = -ENOMEM;
			goto err;
		}
		ret = snprintf(name_symlink, sizeof(name_symlink),
			       "/sys/kernel/debug/mtketh/qdma_sch%ld", i);
		if (ret != strlen(name_symlink)) {
			ret = -ENOMEM;
			goto err;
		}
		debugfs_create_symlink(name, root, name_symlink);
	}

	for (i = 0; i < MTK_QDMA_NUM_QUEUES; i++) {
		ret = snprintf(name, sizeof(name), "qdma_txq%ld", i);
		if (ret != strlen(name)) {
			ret = -ENOMEM;
			goto err;
		}
		ret = snprintf(name_symlink, sizeof(name_symlink),
			       "/sys/kernel/debug/mtketh/qdma_txq%ld", i);
		if (ret != strlen(name_symlink)) {
			ret = -ENOMEM;
			goto err;
		}
		debugfs_create_symlink(name, root, name_symlink);
	}

	eth->xlat464 = devm_kzalloc(eth->dev, sizeof(*eth->xlat464), GFP_KERNEL);
	if (!eth->xlat464) {
		dev_err(eth->dev, "failed to allocate 464xlat config\n");
		ret = -ENOMEM;
		goto err;
	}

	if (mtk_is_netsys_v2_or_greater(eth))
		debugfs_create_file("464xlat", S_IRUGO, root, eth,
				    &mtk_ppe_internal_debugfs_464xlat_fops);

	return 0;

err:
	return ret;
}
