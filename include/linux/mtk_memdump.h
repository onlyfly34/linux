/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_MTK_MEMDUMP_H
#define _LINUX_MTK_MEMDUMP_H

#include <linux/errno.h>
#include <linux/types.h>

struct pt_regs;

enum mtk_memdump_panic_type {
	MTK_MEMDUMP_PANIC_SYSRQ,
	MTK_MEMDUMP_PANIC_WARN,
	MTK_MEMDUMP_PANIC_OOM,
	MTK_MEMDUMP_PANIC_HUNG_TASK,
	MTK_MEMDUMP_PANIC_SOFT_LOCKUP,
	MTK_MEMDUMP_PANIC_HARD_LOCKUP,
	MTK_MEMDUMP_PANIC_RCU_STALL,
	MTK_MEMDUMP_PANIC_MAX,
};

enum mtk_memdump_dump_position {
	MTK_MEMDUMP_DUMP_EARLY,
	MTK_MEMDUMP_DUMP_DEFAULT,
	MTK_MEMDUMP_DUMP_POSITION_MAX,
};

#ifdef CONFIG_MTK_ATF_MEMDUMP
int mtk_memdump_set_dump_enabled(enum mtk_memdump_dump_position position,
				  bool enabled);
bool mtk_memdump_get_dump_enabled(enum mtk_memdump_dump_position position);
void mtk_memdump_set_no_core_info(bool enabled);
bool mtk_memdump_get_no_core_info(void);
int mtk_memdump_set_panic_enabled(enum mtk_memdump_panic_type type,
				  bool enabled);
bool mtk_memdump_get_panic_enabled(enum mtk_memdump_panic_type type);
void mtk_memdump_panic_notify(enum mtk_memdump_panic_type type,
			      struct pt_regs *regs);
void mtk_memdump_panic_force(struct pt_regs *regs);
bool mtk_memdump_panic_triggered(void);
struct pt_regs *mtk_memdump_get_panic_regs(void);
#else
static inline int
mtk_memdump_set_dump_enabled(enum mtk_memdump_dump_position position,
			     bool enabled)
{
	return -EOPNOTSUPP;
}

static inline bool
mtk_memdump_get_dump_enabled(enum mtk_memdump_dump_position position)
{
	return false;
}

static inline void mtk_memdump_set_no_core_info(bool enabled)
{
}

static inline bool mtk_memdump_get_no_core_info(void)
{
	return false;
}

static inline int
mtk_memdump_set_panic_enabled(enum mtk_memdump_panic_type type, bool enabled)
{
	return -EOPNOTSUPP;
}

static inline bool
mtk_memdump_get_panic_enabled(enum mtk_memdump_panic_type type)
{
	return false;
}

static inline void
mtk_memdump_panic_notify(enum mtk_memdump_panic_type type,
			 struct pt_regs *regs)
{
}

static inline void mtk_memdump_panic_force(struct pt_regs *regs)
{
}

static inline bool mtk_memdump_panic_triggered(void)
{
	return false;
}

static inline struct pt_regs *mtk_memdump_get_panic_regs(void)
{
	return NULL;
}
#endif

#endif /* _LINUX_MTK_MEMDUMP_H */
