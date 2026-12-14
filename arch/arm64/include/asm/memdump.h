/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2025 MediaTek Inc.
 *
 * Author: Weijie Gao <weijie.gao@mediatek.com>
 */

#ifndef _ARM64_MEMDUMP_H_
#define _ARM64_MEMDUMP_H_

struct pt_regs;

enum arm64_atf_memdump_end_action {
	ARM64_ATF_MEMDUMP_END_LEGACY = 0,
	ARM64_ATF_MEMDUMP_END_HANG = 1,
	ARM64_ATF_MEMDUMP_END_REBOOT = 2,
	ARM64_ATF_MEMDUMP_END_RETURN = 3,
};

void arm64_atf_memory_dump(int reboot_timeout,
			   enum arm64_atf_memdump_end_action action);
void arm64_atf_memory_dump_save_info(struct pt_regs *regs);
void arm64_atf_memory_dump_save_cpu_regs(struct pt_regs *regs, unsigned int cpu);
void arm64_atf_memory_dump_clean_cache(void);

#endif /* _ARM64_MEMDUMP_H_ */
