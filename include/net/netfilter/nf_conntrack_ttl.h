/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 MediaTek Inc.
 */

#ifndef _NF_CONNTRACK_TTL_H
#define _NF_CONNTRACK_TTL_H
#include <net/net_namespace.h>
#include <linux/netfilter/nf_conntrack_common.h>
#include <linux/netfilter/nf_conntrack_tuple_common.h>
#include <net/netfilter/nf_conntrack.h>
#include <net/netfilter/nf_conntrack_extend.h>

struct nf_conn_ttl {
	u8	ttl[IP_CT_DIR_MAX];
};

static inline
struct nf_conn_ttl *nf_conn_ttl_find(const struct nf_conn *ct)
{
	return nf_ct_ext_find(ct, NF_CT_EXT_TTL);
}

static inline
struct nf_conn_ttl *nf_ct_ttl_ext_add(struct nf_conn *ct, gfp_t gfp)
{
#if IS_ENABLED(CONFIG_NF_CONNTRACK)
	struct nf_conn_ttl *ttl;

	ttl = nf_ct_ext_add(ct, NF_CT_EXT_TTL, gfp);
	if (!ttl) {
		pr_debug("failed to add ttl extension area");
		return NULL;
	}

	memset(ttl, 0, sizeof(struct nf_conn_ttl));

	return ttl;
#else
	return NULL;
#endif
}

#endif /* _NF_CONNTRACK_TTL_H */
