/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2026 MediaTek Inc.
 */

#ifndef MTK_TNL_H
#define MTK_TNL_H

#include <linux/skbuff.h>

struct mtk_tnl_desc {
	u32 entry : 15;
	u32 filled : 3;
	u32 crsn : 5;
	u32 resv1 : 3;
	u32 sport : 4;
	u32 resv2 : 1;
	u32 alg : 1;
	u32 iface : 8;
	u32 wdmaid : 2;
	u32 rxid : 2;
	u32 wcid : 16;
	u32 bssid : 8;
	u32 usr_info : 16;
	u32 tid : 4;
	u32 is_fixedrate : 1;
	u32 is_prior : 1;
	u32 is_sp : 1;
	u32 hf : 1;
	u32 amsdu : 1;
	u32 tops : 6;
	u32 is_decap : 1;
	u32 cdrt : 8;
	u32 is_decrypt : 1;
	u32 is_pppoe : 1;
	u32 resv3 : 2;
	u32 magic_tag_protect : 16;
} __packed;

#define TNL_MAGIC_TAG 0x6789
#define skb_tnl_cdrt(skb) (((struct mtk_tnl_desc *)((skb)->head))->cdrt)
#define skb_tnl_tops(skb) (((struct mtk_tnl_desc *)((skb)->head))->tops)
#define skb_tnl_set_cdrt(skb, cdrt) ((skb_tnl_cdrt(skb)) = (cdrt))
#define skb_tnl_magic_tag(skb) (((struct mtk_tnl_desc *)((skb)->head))->magic_tag_protect)
#define is_tnl_tag_valid(skb) (skb_tnl_magic_tag(skb) == TNL_MAGIC_TAG)
#define skb_tnl_is_pppoe(skb) (((struct mtk_tnl_desc *)((skb)->head))->is_pppoe)

static inline int mtk_skb_copy_head(struct sk_buff *new, struct sk_buff *old)
{
	struct sk_buff *temp = new;
	int need_copy = 0;
	int is_esp = 0;

	if (skb_tnl_tops(old))
		need_copy = 1;

	if (old->inner_protocol == IPPROTO_ESP &&
	    skb_tnl_cdrt(old) && is_tnl_tag_valid(old)) {
		need_copy = 1;
		is_esp = 1;
	}

	while (temp) {
		if (skb_cow_head(temp, skb_headroom(old)))
			return -ENOMEM;

		if (need_copy) {
			memcpy(temp->head, old->head, skb_headroom(old));
			if (is_esp)
				temp->inner_protocol = IPPROTO_ESP;
		}

		temp = temp->next;
	}

	return 0;
}
#endif /* MTK_TNL_H */
