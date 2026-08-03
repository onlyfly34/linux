// SPDX-License-Identifier: GPL-2.0-only
/*
 *  Copyright (C) 2020 Felix Fietkau <nbd@nbd.name>
 */

#include <linux/if_ether.h>
#include <linux/rhashtable.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <net/flow_offload.h>
#include <net/pkt_cls.h>
#include <net/netfilter/nf_conntrack_acct.h>
#include <net/netfilter/nf_conntrack_core.h>
#include <net/netfilter/nf_flow_table.h>
#include <net/dsa.h>
#include <linux/dsa/8021q.h>
#include <net/cfg80211.h>
#include "mtk_eth_soc.h"
#include "mtk_wed.h"

struct mtk_flow_data {
	struct ethhdr eth;

	union {
		struct {
			__be32 src_addr;
			__be32 dst_addr;
		} v4;

		struct {
			struct in6_addr src_addr;
			struct in6_addr dst_addr;
		} v6;
	};

	__be16 src_port;
	__be16 dst_port;

	u16 vlan_in;

	struct {
		struct {
			u16 id;
			__be16 proto;
		} vlans[2];
		u8 num;
	} vlan;
	struct {
		u16 sid;
		u8 num;
	} pppoe;
	struct {
		u16 cdrt_id;
	} ipsec;
	u32 npu_entry;
};

static const struct rhashtable_params mtk_flow_ht_params = {
	.head_offset = offsetof(struct mtk_flow_entry, node),
	.key_offset = offsetof(struct mtk_flow_entry, cookie),
	.key_len = sizeof(unsigned long),
	.automatic_shrinking = true,
};

int (*mtk_flow_offload_get_cdrt)(struct xfrm_state *xs) = NULL;
EXPORT_SYMBOL(mtk_flow_offload_get_cdrt);

static int
mtk_flow_set_ipv4_addr(struct mtk_eth *eth, struct mtk_foe_entry *foe,
		       struct mtk_flow_data *data, bool egress)
{
	return mtk_foe_entry_set_ipv4_tuple(eth, foe, egress,
					    data->v4.src_addr, data->src_port,
					    data->v4.dst_addr, data->dst_port);
}

static int
mtk_flow_set_ipv6_addr(struct mtk_eth *eth, struct mtk_foe_entry *foe,
		       struct mtk_flow_data *data)
{
	return mtk_foe_entry_set_ipv6_tuple(eth, foe,
					    data->v6.src_addr.s6_addr32, data->src_port,
					    data->v6.dst_addr.s6_addr32, data->dst_port);
}

static void
mtk_flow_offload_mangle_eth(const struct flow_action_entry *act, void *eth)
{
	void *dest = eth + act->mangle.offset;
	const void *src = &act->mangle.val;

	if (act->mangle.offset > 8)
		return;

	if (act->mangle.mask == 0xffff) {
		src += 2;
		dest += 2;
	}

	memcpy(dest, src, act->mangle.mask ? 2 : 4);
}

static int
mtk_flow_get_wdma_info(struct net_device *dev, const u8 *addr, struct mtk_wdma_info *info)
{
	struct net_device_path_stack stack;
	struct net_device_path *path;
	int err;

	if (!dev)
		return -ENODEV;

	if (!IS_ENABLED(CONFIG_NET_MEDIATEK_SOC_WED))
		return -1;

	rcu_read_lock();
	err = dev_fill_forward_path(dev, addr, &stack);
	rcu_read_unlock();
	if (err)
		return err;

	path = &stack.path[stack.num_paths - 1];
	if (path->type != DEV_PATH_MTK_WDMA)
		return -1;

	info->wdma_idx = path->mtk_wdma.wdma_idx;
	info->queue = path->mtk_wdma.queue;
	info->bss = path->mtk_wdma.bss;
	info->wcid = path->mtk_wdma.wcid;
	info->amsdu = path->mtk_wdma.amsdu;

	return 0;
}


static int
mtk_flow_mangle_ports(const struct flow_action_entry *act,
		      struct mtk_flow_data *data)
{
	u32 val = ntohl(act->mangle.val);

	switch (act->mangle.offset) {
	case 0:
		if (act->mangle.mask == ~htonl(0xffff))
			data->dst_port = cpu_to_be16(val);
		else
			data->src_port = cpu_to_be16(val >> 16);
		break;
	case 2:
		data->dst_port = cpu_to_be16(val);
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static int
mtk_flow_mangle_ipv4(const struct flow_action_entry *act,
		     struct mtk_flow_data *data)
{
	__be32 *dest;

	switch (act->mangle.offset) {
	case offsetof(struct iphdr, saddr):
		dest = &data->v4.src_addr;
		break;
	case offsetof(struct iphdr, daddr):
		dest = &data->v4.dst_addr;
		break;
	default:
		return -EINVAL;
	}

	memcpy(dest, &act->mangle.val, sizeof(u32));

	return 0;
}

/*
 * Inspect *dev as a DSA user netdev.  On success, substitute *dev with
 * the conduit netdev, return the DSA user port's dp->index, and in
 * *push_vid hand back either 0 (native MTK tag; the PPE injects its
 * magic etype later via mtk_foe_entry_set_dsa()) or the outer 802.1Q
 * VID the PPE should push on the egressing frame (tag_8021q taggers
 * that use an outer Q-in-Q tag with a standalone per-port VID, i.e.
 * the MxL862xx tag_8021q tagger).
 *
 * push_vid may be NULL for callers that only want the idev->conduit
 * substitution (e.g. ingress-side ppe_idx selection, where no VID
 * is to be pushed on the flow entry).
 *
 * Other tag_8021q-based taggers (sja1105, ocelot_8021q, ...) use
 * different tag layers and/or bridge-scoped VIDs; do not extend the
 * switch below to cover them without per-tagger review.
 */
static int
mtk_flow_get_dsa_port(struct net_device **dev, u16 *push_vid)
{
#if IS_ENABLED(CONFIG_NET_DSA)
	struct dsa_port *dp;

	dp = dsa_port_from_netdev(*dev);
	if (IS_ERR(dp))
		return -ENODEV;

	switch (dp->cpu_dp->tag_ops->proto) {
	case DSA_TAG_PROTO_MTK:
		if (push_vid)
			*push_vid = 0;
		break;
	case DSA_TAG_PROTO_MXL862_8021Q:
		if (push_vid)
			*push_vid = dsa_tag_8021q_standalone_vid(dp);
		break;
	default:
		return -ENODEV;
	}

	*dev = dsa_port_to_conduit(dp);

	return dp->index;
#else
	return -ENODEV;
#endif
}

/* struct nf_conn::mark only exists with CONFIG_NF_CONNTRACK_MARK */
static inline u32 mtk_flow_get_ct_mark(const struct nf_conn *ct)
{
#if IS_ENABLED(CONFIG_NF_CONNTRACK_MARK)
	return READ_ONCE(ct->mark);
#else
	return 0;
#endif
}

static void
mtk_foe_to_ct_tuple(struct mtk_eth *eth, struct mtk_foe_entry *foe,
		    struct nf_conntrack_tuple *tuple)
{
	int i, pkt_type;

	pkt_type = mtk_get_ib1_pkt_type(eth, foe->ib1);

	memset(tuple, 0, sizeof(*tuple));
	tuple->dst.protonum = FIELD_GET(MTK_FOE_IB1_UDP, foe->ib1)
			      ? IPPROTO_UDP : IPPROTO_TCP;

	switch (pkt_type) {
	case MTK_PPE_PKT_TYPE_IPV4_HNAPT:
	case MTK_PPE_PKT_TYPE_IPV4_DSLITE:
		tuple->src.l3num = AF_INET;
		tuple->src.u3.ip = htonl(foe->ipv4.orig.src_ip);
		tuple->dst.u3.ip = htonl(foe->ipv4.orig.dest_ip);
		tuple->src.u.all = htons(foe->ipv4.orig.src_port);
		tuple->dst.u.all = htons(foe->ipv4.orig.dest_port);
		break;
	case MTK_PPE_PKT_TYPE_IPV6_ROUTE_5T:
	case MTK_PPE_PKT_TYPE_IPV6_6RD:
		tuple->src.l3num = AF_INET6;
		for (i = 0; i < 4; i++) {
			tuple->src.u3.in6.s6_addr32[i] = htonl(foe->ipv6.src_ip[i]);
			tuple->dst.u3.in6.s6_addr32[i] = htonl(foe->ipv6.dest_ip[i]);
		}
		tuple->src.u.all = htons(foe->ipv6.src_port);
		tuple->dst.u.all = htons(foe->ipv6.dest_port);
		break;
	}
}

static int
mtk_flow_get_ct_dir(struct mtk_eth *eth, struct mtk_foe_entry *foe)
{
	struct nf_conntrack_tuple foe_tuple;
	struct nf_conntrack_tuple_hash *h;
	int dir;

	if (!eth || !foe)
		return -EINVAL;

	mtk_foe_to_ct_tuple(eth, foe, &foe_tuple);

	h = nf_conntrack_find_get(&init_net, &nf_ct_zone_dflt, &foe_tuple);
	if (!h)
		return -ENOENT;

	dir = NF_CT_DIRECTION(h);
	nf_ct_put(nf_ct_tuplehash_to_ctrack(h));

	return dir;
}

static bool
mtk_flow_is_tcp_ack(struct mtk_eth *eth, struct mtk_foe_entry *foe,
		    struct nf_conn *ct)
{
	const struct nf_conn_counter *counters;
	struct nf_conn_acct *acct;
	u64 packets[IP_CT_DIR_MAX], bytes[IP_CT_DIR_MAX], avg[IP_CT_DIR_MAX];
	int dir;

	if (!ct)
		return false;

	dir = mtk_flow_get_ct_dir(eth, foe);
	if (dir < 0 || dir >= IP_CT_DIR_MAX)
		return false;

	acct = nf_conn_acct_find(ct);
	if (!acct)
		return false;

	counters = acct->counter;
	packets[dir] = atomic64_read(&counters[dir].packets);
	bytes[dir] = atomic64_read(&counters[dir].bytes);
	packets[!dir] = atomic64_read(&counters[!dir].packets);
	bytes[!dir] = atomic64_read(&counters[!dir].bytes);

	/* Avoid division by zero */
	if (!packets[dir] || !packets[!dir])
		return false;

	avg[dir] = div64_u64(bytes[dir], packets[dir]);
	avg[!dir] = div64_u64(bytes[!dir], packets[!dir]);

	/* TCP ACKs are small packets (<= 64 bytes) compared to data packets */
	return (avg[dir] <= 64 && avg[dir] < avg[!dir]);
}

static int
mtk_flow_set_output_device(struct mtk_eth *eth, struct mtk_foe_entry *foe,
			   struct net_device *idev, struct net_device *odev,
			   struct flow_cls_offload *f, const u8 *dest_mac,
			   int *wed_index, int dscp)
{
	struct net_device *odev_conduit = odev;
	struct mtk_wdma_info info = {};
	struct nf_conn *ct = NULL;
	struct mtk_mac *mac;
	u32 ct_mark = 0;
	int err, pse_port, dsa_port, queue;
	u16 push_vid = 0;
	u8 dsa_queue_count = READ_ONCE(eth->dsa_queue_count);

	if (mtk_flow_get_wdma_info(odev, dest_mac, &info) == 0) {
		mtk_foe_entry_set_wdma(eth, foe, info.wdma_idx, info.queue,
				       info.bss, info.wcid, info.amsdu);
		if (mtk_is_netsys_v2_or_greater(eth)) {
			switch (info.wdma_idx) {
			case 0:
				pse_port = PSE_WDMA0_PORT;
				break;
			case 1:
				pse_port = PSE_WDMA1_PORT;
				break;
			case 2:
				pse_port = PSE_WDMA2_PORT;
				break;
			default:
				return -EINVAL;
			}
		} else {
			pse_port = 3;
		}
		*wed_index = info.wdma_idx;
		goto out;
	}

	dsa_port = mtk_flow_get_dsa_port(&odev_conduit, &push_vid);

	if (odev_conduit == eth->netdev[0])
		pse_port = PSE_GDM1_PORT;
	else if (odev_conduit == eth->netdev[1])
		pse_port = PSE_GDM2_PORT;
	else if (odev_conduit == eth->netdev[2])
		pse_port = PSE_GDM3_PORT;
	else
		return -EOPNOTSUPP;

	if (dsa_port >= 0) {
		if (push_vid) {
			err = mtk_foe_entry_set_vlan(eth, foe, push_vid);
			if (err)
				return err;
		} else {
			mtk_foe_entry_set_dsa(eth, foe, dsa_port);
		}
	}

	if (dsa_port >= 0 && dsa_port < MTK_DSA_USER_PORT_MAX) {
		mac = netdev_priv(odev_conduit);
		queue = mac->dsa_queue_base + mac->dsa_port_rank[dsa_port];
	} else {
		queue = (pse_port == PSE_GDM3_PORT) ? 2 : pse_port - 1;
	}

	if (f->flow && f->flow->ct) {
		ct = f->flow->ct;
		ct_mark = mtk_flow_get_ct_mark(ct);
	}

	/* Prevent the L4S packet enter QDMA repeatedly */
	if (eth->l4s_toggle && mtk_dev_is_wireless(idev)) {
		/* Set the original destination port to tops entry */
		mtk_foe_entry_set_tops_entry(eth, foe, pse_port);
		pse_port = PSE_TDMA_PORT;
	} else if ((eth->qos_toggle == 2 || eth->qos_toggle == 3) &&
		   mtk_ppe_check_pppq_path(eth, idev, odev, dsa_port)) {
		if ((dsa_port >= 0) && ct && nf_ct_protonum(ct) == IPPROTO_TCP) {
			/* Dispatch the IPv4/IPv6 TCP Ack packets to the high-priority
			 * queue, assuming they are less than 64 bytes.
			 */
			if (mtk_flow_is_tcp_ack(eth, foe, ct) &&
			    queue + dsa_queue_count < MTK_QDMA_NUM_QUEUES)
				queue += dsa_queue_count;
		}
		mtk_foe_entry_set_queue(eth, foe, queue & MTK_QDMA_QUEUE_MASK);
	} else if (eth->qos_toggle == 1 || (ct_mark & MTK_QDMA_QUEUE_MASK) >= 15) {
		u8 qos_ul_toggle;

		if (eth->qos_toggle == 2)
			qos_ul_toggle = ((ct_mark >> 16) & MTK_QDMA_QUEUE_MASK) >= 15 ? 1 : 0;
		else
			qos_ul_toggle = ((ct_mark >> 16) & MTK_QDMA_QUEUE_MASK) >= 1 ? 1 : 0;

		if (qos_ul_toggle == 1) {
			if (odev == eth->netdev[1])
				mtk_foe_entry_set_queue(eth, foe, (ct_mark >> 16) & MTK_QDMA_QUEUE_MASK);
			else
				mtk_foe_entry_set_queue(eth, foe, ct_mark & MTK_QDMA_QUEUE_MASK);
		} else
			mtk_foe_entry_set_queue(eth, foe, ct_mark & MTK_QDMA_QUEUE_MASK);
	}

out:
	mtk_foe_entry_set_pse_port(eth, foe, pse_port);

	return 0;
}

static bool
mtk_flow_is_valid_idev(const struct mtk_eth *eth, const struct net_device *idev)
{
	size_t i;

	if (!idev)
		return false;

	for (i = 0; i < ARRAY_SIZE(eth->netdev); i++) {
		if (!eth->netdev[i])
			continue;

		if (idev->netdev_ops == eth->netdev[i]->netdev_ops)
			return true;
	}

	return false;
}

/* Check whether @dev is a station-mode port without 4-address support, e.g. an
 * apcli uplink.
 */
static bool
mtk_flow_is_dev_3addr_sta(const struct net_device *dev)
{
#if IS_ENABLED(CONFIG_CFG80211_HEADERS)
	struct wireless_dev *wdev = dev ? dev->ieee80211_ptr : NULL;

	return wdev && wdev->iftype == NL80211_IFTYPE_STATION && !wdev->use_4addr;
#else
	return false;
#endif
}

static bool
mtk_is_464xlat_offloadable(struct mtk_eth *eth, struct mtk_foe_entry *entry)
{
	struct nf_conntrack_tuple_hash *h;
	struct nf_conntrack_tuple tuple;
	struct nf_conn *ct;
	u32 ct_mark, pkt_type;

	pkt_type = mtk_get_ib1_pkt_type(eth, entry->ib1);

	if (pkt_type == MTK_PPE_PKT_TYPE_464XLAT_46 &&
	    !mtk_is_netsys_v3_or_greater(eth))
		return false;

	mtk_foe_to_ct_tuple(eth, entry, &tuple);

	h = nf_conntrack_find_get(&init_net, &nf_ct_zone_dflt, &tuple);
	if (!h)
		return true;

	ct = nf_ct_tuplehash_to_ctrack(h);
	ct_mark = mtk_flow_get_ct_mark(ct) & 0xff;
	nf_ct_put(ct);

	/* Skip hardware offload if the conntrack entry was marked before
	 * 464XLAT translation, indicating this flow should not be offloaded.
	 */
	if (ct_mark == MTK_PPE_EXCEPTION_TAG)
		return false;

	return true;
}

static struct mtk_foe_entry *
mtk_find_tuple_in_ppe(struct mtk_eth *eth, int *ppe_index, bool is_v6,
		      struct mtk_flow_data *data)
{
	struct mtk_ppe *ppe;
	struct mtk_foe_entry *hwe, *target = NULL;
	int state, pkt_type, found = 0;
	int i, j;
	u32 src_ip[4] = {0}, dest_ip[4] = {0};
	u16 src_port, dest_port;

	if (!is_v6) {
		src_ip[0] = be32_to_cpu(data->v4.src_addr);
		dest_ip[0] = be32_to_cpu(data->v4.dst_addr);
	} else {
		for (i = 0; i < 4; i++) {
			src_ip[i] = be32_to_cpu(data->v6.src_addr.s6_addr32[i]);
			dest_ip[i] = be32_to_cpu(data->v6.dst_addr.s6_addr32[i]);
		}
	}

	src_port = be16_to_cpu(data->src_port);
	dest_port = be16_to_cpu(data->dst_port);

	for (i = 0; i < eth->soc->ppe_num; i++) {
		ppe = eth->ppe[i];

		for (j = 0; j < MTK_PPE_ENTRIES; j++) {
			hwe = mtk_foe_get_entry(ppe, j);
			state = FIELD_GET(MTK_FOE_IB1_STATE, hwe->ib1);
			pkt_type = mtk_get_ib1_pkt_type(eth, hwe->ib1);

			if (state != MTK_FOE_STATE_UNBIND)
				continue;

			if (!is_v6) {
				/* find IPV4_HNAPT entry for 4to6 xlat */
				if (pkt_type != MTK_PPE_PKT_TYPE_IPV4_HNAPT)
					continue;

				if (dest_ip[0] == hwe->ipv4.orig.dest_ip &&
				    src_port == hwe->ipv4.orig.src_port &&
				    dest_port == hwe->ipv4.orig.dest_port) {
					found++;
					target = hwe;
					*ppe_index = i;
				}
			} else {
				/* find IPV6_5T_ROUTE entry for 6to4 xlat */
				if (pkt_type != MTK_PPE_PKT_TYPE_IPV6_ROUTE_5T)
					continue;

				if (!memcmp(&hwe->ipv6.src_ip, src_ip, sizeof(hwe->ipv6.src_ip)) &&
				    src_port == hwe->ipv6.src_port &&
				    dest_port == hwe->ipv6.dest_port) {
					found++;
					target = hwe;
					*ppe_index = i;
				}
			}
		}
	}

	return (found == 1) ? target : NULL;
}

static int
mtk_flow_offload_replace(struct mtk_eth *eth, struct flow_cls_offload *f,
			 int ppe_index)
{
	struct flow_rule *rule = flow_cls_offload_flow_rule(f);
	struct net_device *idev = NULL, *odev = NULL;
	struct flow_action_entry *act;
	struct mtk_flow_data data = {};
	struct mtk_foe_entry foe, *target = NULL;
	struct mtk_flow_entry *entry;
	int offload_type = 0;
	int wed_index = -1;
	u16 addr_type = 0;
	u8 l4proto = 0;
	u8 dscp = 0;
	u8 ttl = 0;
	int err = 0;
	int i;

	if (rhashtable_lookup(&eth->flow_table, &f->cookie, mtk_flow_ht_params))
		return -EEXIST;

	if (f->flow && f->flow->ct &&
	    mtk_flow_get_ct_mark(f->flow->ct) == MTK_PPE_EXCEPTION_TAG)
		return -EOPNOTSUPP;

	if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META)) {
		struct flow_match_meta match;

		flow_rule_match_meta(rule, &match);
		if (mtk_is_netsys_v2_or_greater(eth)) {
			idev = __dev_get_by_index(&init_net, match.key->ingress_ifindex);
			/*
			 * If idev is a DSA user netdev, substitute it with
			 * its conduit so the valid-idev check below passes
			 * and ppe_index picks up the conduit's PPE engine.
			 * Without this, upstream flows from a DSA user port
			 * (e.g. MxL862xx lanN) install on ppe[0] while the
			 * conduit's GDMA routes ingress through its own
			 * ppe[mac->ppe_idx]; the lookup misses and the
			 * flow never binds in HW.
			 */
			mtk_flow_get_dsa_port(&idev, NULL);
			if (mtk_flow_is_valid_idev(eth, idev)) {
				struct mtk_mac *mac = netdev_priv(idev);

				if (WARN_ON(mac->ppe_idx >= eth->soc->ppe_num))
					return -EINVAL;

				ppe_index = mac->ppe_idx;
			}
		}
	} else {
		return -EOPNOTSUPP;
	}

	if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_CONTROL)) {
		struct flow_match_control match;

		flow_rule_match_control(rule, &match);
		addr_type = match.key->addr_type;

		if (flow_rule_has_control_flags(match.mask->flags,
						f->common.extack))
			return -EOPNOTSUPP;
	} else {
		return -EOPNOTSUPP;
	}

	if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_BASIC)) {
		struct flow_match_basic match;

		flow_rule_match_basic(rule, &match);
		l4proto = match.key->ip_proto;
	} else {
		return -EOPNOTSUPP;
	}

	if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_IP)) {
		struct flow_match_ip match;

		flow_rule_match_ip(rule, &match);
		dscp = match.key->tos;
		ttl = match.key->ttl;
	}

	switch (addr_type) {
	case 0:
		offload_type = MTK_PPE_PKT_TYPE_BRIDGE;
		if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_ETH_ADDRS)) {
			struct flow_match_eth_addrs match;

			flow_rule_match_eth_addrs(rule, &match);
			memcpy(data.eth.h_dest, match.key->dst, ETH_ALEN);
			memcpy(data.eth.h_source, match.key->src, ETH_ALEN);
		} else {
			return -EOPNOTSUPP;
		}

		if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_VLAN)) {
			struct flow_match_vlan match;

			flow_rule_match_vlan(rule, &match);

			if (match.key->vlan_tpid != cpu_to_be16(ETH_P_8021Q))
				return -EOPNOTSUPP;

			data.vlan_in = match.key->vlan_id;
		}
		break;
	case FLOW_DISSECTOR_KEY_IPV4_ADDRS:
		offload_type = MTK_PPE_PKT_TYPE_IPV4_HNAPT;
		break;
	case FLOW_DISSECTOR_KEY_IPV6_ADDRS:
		offload_type = MTK_PPE_PKT_TYPE_IPV6_ROUTE_5T;
		break;
	default:
		return -EOPNOTSUPP;
	}

	flow_action_for_each(i, act, &rule->action) {
		switch (act->id) {
		case FLOW_ACTION_MANGLE:
			if (offload_type == MTK_PPE_PKT_TYPE_BRIDGE)
				return -EOPNOTSUPP;
			if (act->mangle.htype == FLOW_ACT_MANGLE_HDR_TYPE_ETH)
				mtk_flow_offload_mangle_eth(act, &data.eth);
			break;
		case FLOW_ACTION_REDIRECT:
			odev = act->dev;
			break;
		case FLOW_ACTION_CSUM:
			break;
		case FLOW_ACTION_VLAN_PUSH:
			if (data.vlan.num + data.pppoe.num == 2 ||
			    act->vlan.proto != htons(ETH_P_8021Q))
				return -EOPNOTSUPP;

			data.vlan.vlans[data.vlan.num].id = act->vlan.vid;
			data.vlan.vlans[data.vlan.num].proto = act->vlan.proto;
			data.vlan.num++;
			break;
		case FLOW_ACTION_VLAN_POP:
			break;
		case FLOW_ACTION_PPPOE_PUSH:
			if (data.pppoe.num == 1 ||
			    data.vlan.num == 2)
				return -EOPNOTSUPP;

			data.pppoe.sid = act->pppoe.sid;
			data.pppoe.num++;
			break;
		case FLOW_ACTION_IPSEC_PUSH:
			if (!mtk_flow_offload_get_cdrt)
				return -EOPNOTSUPP;

			data.ipsec.cdrt_id = mtk_flow_offload_get_cdrt(&act->ipsec.xs);
			if (data.ipsec.cdrt_id == 0)
				return -EOPNOTSUPP;
			break;
		case FLOW_ACTION_NPU_ENCAP:
			data.npu_entry = act->npu.npu_entry;
			if (act->npu.dst) {
				struct xfrm_state *xs_old = dst_xfrm(act->npu.dst);
				struct xfrm_state *xs;

				if (!xs_old)
					return -EOPNOTSUPP;
				/*
				 * Since the xfrm_state in tunnel dst_entry may out-of-date
				 * by rekey. Try to find new xfrm_state here.
				 */
				xs = xfrm_state_lookup_byaddr(dev_net(act->npu.dst->dev),
							      xs_old->mark.v, &xs_old->id.daddr,
							      &xs_old->props.saddr, xs_old->id.proto,
							      xs_old->props.family);
				if (!xs)
					return -EOPNOTSUPP;

				data.ipsec.cdrt_id = mtk_flow_offload_get_cdrt(xs);
				xfrm_state_put(xs);
				if (data.ipsec.cdrt_id == 0)
					return -EOPNOTSUPP;
			}
			break;
		default:
			return -EOPNOTSUPP;
		}
	}

	if (mtk_is_xlat464_enabled() && !strncmp(idev->name, "464-", 4)) {
		/* IPv4 packets arriving from a 464xlat device are 6-to-4 (XLAT64),
		 * IPv6 packets arriving from a 464xlat device are 4-to-6 (XLAT46).
		 */
		if (addr_type == FLOW_DISSECTOR_KEY_IPV4_ADDRS)
			offload_type = MTK_PPE_PKT_TYPE_464XLAT_64;
		else if (addr_type == FLOW_DISSECTOR_KEY_IPV6_ADDRS)
			offload_type = MTK_PPE_PKT_TYPE_464XLAT_46;
	}

	/* Frames leaving a 3-address station-mode port must be sourced from the
	 * port's own address, so rewrite the source MAC to @odev's.
	 */
	if (offload_type != MTK_PPE_PKT_TYPE_BRIDGE &&
	    mtk_flow_is_dev_3addr_sta(odev))
		ether_addr_copy(data.eth.h_source, odev->dev_addr);

	if (!is_valid_ether_addr(data.eth.h_source) ||
	    !is_valid_ether_addr(data.eth.h_dest))
		return -EINVAL;

	err = mtk_foe_entry_prepare(eth, &foe, offload_type, l4proto, 0,
				    data.eth.h_source, data.eth.h_dest);
	if (err)
		return err;

	if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_PORTS)) {
		struct flow_match_ports ports;

		if (offload_type == MTK_PPE_PKT_TYPE_BRIDGE)
			return -EOPNOTSUPP;

		flow_rule_match_ports(rule, &ports);
		data.src_port = ports.key->src;
		data.dst_port = ports.key->dst;
	} else if (offload_type != MTK_PPE_PKT_TYPE_BRIDGE) {
		return -EOPNOTSUPP;
	}

	mtk_foe_entry_set_dscp(eth, &foe, dscp);

	if (addr_type == FLOW_DISSECTOR_KEY_IPV4_ADDRS) {
		struct flow_match_ipv4_addrs addrs;

		flow_rule_match_ipv4_addrs(rule, &addrs);

		if (mtk_is_xlat464_enabled() && offload_type == MTK_PPE_PKT_TYPE_464XLAT_64) {
			/* Build CLAT src: NAT64 prefix/96 + IPv4 src */
			memcpy(&data.v6.src_addr, &eth->xlat464->prefix, sizeof(struct in6_addr));
			data.v6.src_addr.s6_addr32[3] = addrs.key->src;

			/* Look up the PPE-learned IPv6 entry by (v6 src, sport, dport) */
			target = mtk_find_tuple_in_ppe(eth, &ppe_index, true, &data);
			if (!target)
				return -EINVAL;

			for (i = 0; i < 4; i++)
				data.v6.dst_addr.s6_addr32[i] =
					be32_to_cpu(target->ipv6.dest_ip[i]);

			foe.ipv6_6rd.ttl = ttl ? ttl : 127;
			foe.ipv6_6rd.flag = IP_DF >> 13; /* Do not fragment, without offset */
			foe.ipv6.udf |= FIELD_PREP(MTK_FOE_UDF_6RDA_IP4_ID_INC_EN, 1);

			mtk_flow_set_ipv6_addr(eth, &foe, &data);

			if (!mtk_is_464xlat_offloadable(eth, &foe))
				return -EOPNOTSUPP;
		}

		data.v4.src_addr = addrs.key->src;
		data.v4.dst_addr = addrs.key->dst;

		mtk_flow_set_ipv4_addr(eth, &foe, &data, false);
	}

	if (addr_type == FLOW_DISSECTOR_KEY_IPV6_ADDRS) {
		struct flow_match_ipv6_addrs addrs;

		flow_rule_match_ipv6_addrs(rule, &addrs);

		if (mtk_is_xlat464_enabled() && offload_type == MTK_PPE_PKT_TYPE_464XLAT_46) {
			/* Extract IPv4 dst from the low-order 32 bits of the IPv6 dst */
			data.v4.dst_addr = addrs.key->dst.s6_addr32[3];

			/* Look up the PPE-learned IPv4 entry by (v4 dst, sport, dport) */
			target = mtk_find_tuple_in_ppe(eth, &ppe_index, false, &data);
			if (!target)
				return -EINVAL;

			data.v4.src_addr = be32_to_cpu(target->ipv4.orig.src_ip);

			foe.dslite.hop_limit = ttl ? ttl : 127;

			mtk_flow_set_ipv4_addr(eth, &foe, &data, false);

			if (!mtk_is_464xlat_offloadable(eth, &foe))
				return -EOPNOTSUPP;
		}

		data.v6.src_addr = addrs.key->src;
		data.v6.dst_addr = addrs.key->dst;

		mtk_flow_set_ipv6_addr(eth, &foe, &data);
	}

	flow_action_for_each(i, act, &rule->action) {
		if (act->id != FLOW_ACTION_MANGLE)
			continue;

		if (offload_type == MTK_PPE_PKT_TYPE_BRIDGE)
			return -EOPNOTSUPP;

		switch (act->mangle.htype) {
		case FLOW_ACT_MANGLE_HDR_TYPE_TCP:
		case FLOW_ACT_MANGLE_HDR_TYPE_UDP:
			err = mtk_flow_mangle_ports(act, &data);
			break;
		case FLOW_ACT_MANGLE_HDR_TYPE_IP4:
			err = mtk_flow_mangle_ipv4(act, &data);
			break;
		case FLOW_ACT_MANGLE_HDR_TYPE_ETH:
			/* handled earlier */
			break;
		default:
			return -EOPNOTSUPP;
		}

		if (err)
			return err;
	}

	if (addr_type == FLOW_DISSECTOR_KEY_IPV4_ADDRS) {
		err = mtk_flow_set_ipv4_addr(eth, &foe, &data, true);
		if (err)
			return err;
	}

	err = mtk_flow_set_output_device(eth, &foe, idev, odev, f,
					 data.eth.h_dest, &wed_index, dscp);
	if (err)
		return err;

	if (wed_index >= 0 && (err = mtk_wed_flow_add(wed_index)) < 0)
		return err;

	if (offload_type == MTK_PPE_PKT_TYPE_BRIDGE)
		foe.bridge.vlan = data.vlan_in;

	for (i = 0; i < data.vlan.num; i++) {
		err = mtk_foe_entry_set_vlan(eth, &foe, data.vlan.vlans[i].id);
		if (err)
			return err;
	}

	if (data.pppoe.num == 1)
		mtk_foe_entry_set_pppoe(eth, &foe, data.pppoe.sid);

	if (data.ipsec.cdrt_id) {
		mtk_foe_entry_set_cdrt(eth, &foe, data.ipsec.cdrt_id);
		mtk_foe_entry_set_tport(eth, &foe, TPORT_EIP197_QDMA);
	}

	if (data.npu_entry) {
		mtk_foe_entry_set_tops_entry(eth, &foe, data.npu_entry);
		if (data.ipsec.cdrt_id)
			mtk_foe_entry_set_tport(eth, &foe, TPORT_NPU_EIP197_QDMA);
		else
			mtk_foe_entry_set_tport(eth, &foe, TPORT_NPU_QDMA);
	}

	entry = kzalloc(sizeof(*entry), GFP_KERNEL);
	if (!entry)
		return -ENOMEM;

	entry->cookie = f->cookie;
	memcpy(&entry->data, &foe, sizeof(entry->data));
	entry->wed_index = wed_index;
	entry->ppe_index = ppe_index;

	err = mtk_foe_entry_commit(eth->ppe[entry->ppe_index], entry);
	if (err < 0)
		goto free;

	err = rhashtable_insert_fast(&eth->flow_table, &entry->node,
				     mtk_flow_ht_params);
	if (err < 0)
		goto clear;

	return 0;

clear:
	mtk_foe_entry_clear(eth->ppe[entry->ppe_index], entry);
free:
	kfree(entry);
	if (wed_index >= 0)
	    mtk_wed_flow_remove(wed_index);
	return err;
}

static int
mtk_flow_offload_destroy(struct mtk_eth *eth, struct flow_cls_offload *f)
{
	struct mtk_flow_entry *entry;

	entry = rhashtable_lookup(&eth->flow_table, &f->cookie,
				  mtk_flow_ht_params);
	if (!entry)
		return -ENOENT;

	mtk_foe_entry_clear(eth->ppe[entry->ppe_index], entry);
	rhashtable_remove_fast(&eth->flow_table, &entry->node,
			       mtk_flow_ht_params);
	if (entry->wed_index >= 0)
		mtk_wed_flow_remove(entry->wed_index);
	kfree(entry);

	return 0;
}

static int
mtk_flow_offload_stats(struct mtk_eth *eth, struct flow_cls_offload *f)
{
	struct mtk_flow_entry *entry;
	u64 packets, bytes;
	int idle;

	entry = rhashtable_lookup(&eth->flow_table, &f->cookie,
				  mtk_flow_ht_params);
	if (!entry)
		return -ENOENT;

	packets = entry->packets;
	bytes = entry->bytes;
	mtk_foe_entry_get_stats(eth->ppe[entry->ppe_index], entry, &idle);
	f->stats.pkts += entry->packets - packets;
	f->stats.bytes += entry->bytes - bytes;
	f->stats.lastused = jiffies - idle * HZ;

	return 0;
}

static DEFINE_MUTEX(mtk_flow_offload_mutex);

int mtk_flow_offload_cmd(struct mtk_eth *eth, struct flow_cls_offload *cls,
			 int ppe_index)
{
	int err;

	mutex_lock(&mtk_flow_offload_mutex);
	switch (cls->command) {
	case FLOW_CLS_REPLACE:
		err = mtk_flow_offload_replace(eth, cls, ppe_index);
		break;
	case FLOW_CLS_DESTROY:
		err = mtk_flow_offload_destroy(eth, cls);
		break;
	case FLOW_CLS_STATS:
		err = mtk_flow_offload_stats(eth, cls);
		break;
	default:
		err = -EOPNOTSUPP;
		break;
	}
	mutex_unlock(&mtk_flow_offload_mutex);

	return err;
}

static int
mtk_eth_setup_tc_block_cb(enum tc_setup_type type, void *type_data, void *cb_priv)
{
	struct flow_cls_offload *cls = type_data;
	struct net_device *dev = cb_priv;
	struct mtk_mac *mac;
	struct mtk_eth *eth;

	mac = netdev_priv(dev);
	eth = mac->hw;

	if (!tc_can_offload(dev))
		return -EOPNOTSUPP;

	if (type != TC_SETUP_CLSFLOWER)
		return -EOPNOTSUPP;

	return mtk_flow_offload_cmd(eth, cls, 0);
}

static int
mtk_eth_setup_tc_block(struct net_device *dev, struct flow_block_offload *f)
{
	struct mtk_mac *mac = netdev_priv(dev);
	struct mtk_eth *eth = mac->hw;
	static LIST_HEAD(block_cb_list);
	struct flow_block_cb *block_cb;
	flow_setup_cb_t *cb;

	if (!eth->soc->offload_version)
		return -EOPNOTSUPP;

	if (f->binder_type != FLOW_BLOCK_BINDER_TYPE_CLSACT_INGRESS)
		return -EOPNOTSUPP;

	cb = mtk_eth_setup_tc_block_cb;
	f->driver_block_list = &block_cb_list;

	switch (f->command) {
	case FLOW_BLOCK_BIND:
		block_cb = flow_block_cb_lookup(f->block, cb, dev);
		if (block_cb) {
			flow_block_cb_incref(block_cb);
			return 0;
		}
		block_cb = flow_block_cb_alloc(cb, dev, dev, NULL);
		if (IS_ERR(block_cb))
			return PTR_ERR(block_cb);

		flow_block_cb_incref(block_cb);
		flow_block_cb_add(block_cb, f);
		list_add_tail(&block_cb->driver_list, &block_cb_list);
		return 0;
	case FLOW_BLOCK_UNBIND:
		block_cb = flow_block_cb_lookup(f->block, cb, dev);
		if (!block_cb)
			return -ENOENT;

		if (!flow_block_cb_decref(block_cb)) {
			flow_block_cb_remove(block_cb, f);
			list_del(&block_cb->driver_list);
		}
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

int mtk_eth_setup_tc(struct net_device *dev, enum tc_setup_type type,
		     void *type_data)
{
	switch (type) {
	case TC_SETUP_BLOCK:
	case TC_SETUP_FT:
		return mtk_eth_setup_tc_block(dev, type_data);
	default:
		return -EOPNOTSUPP;
	}
}

int mtk_eth_offload_init(struct mtk_eth *eth)
{
	return rhashtable_init(&eth->flow_table, &mtk_flow_ht_params);
}
