// SPDX-License-Identifier: GPL-2.0
/*
 * Driver for Aeonsemi PHY
 *
 * Author: aeonsemi
 *
 * Copyright (C) 2024 Aeonsemi, Inc.
 *
 * Supported Linux kernel versions: v6.12 Mainline
 */

#include <linux/bitfield.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy.h>

#include <linux/regmap.h>
#include <linux/mfd/syscon.h>
#include <linux/unaligned.h>

#include <linux/ethtool.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/math64.h>
#include <linux/mii_timestamper.h>
#include <linux/net_tstamp.h>
#include <linux/netdevice.h>
#include <linux/ptp_classify.h>
#include <linux/skbuff.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#include "as2xxxx.h"

#define AS21XXX_FW_BIN "as21x1x_fw.bin"
#define AS22XXX_FW_BIN "as22x1x_fw.bin"

#define VEND1_GLB_REG_CPU_RESET_ADDR_LO_BASEADDR 0x3
#define VEND1_GLB_REG_CPU_RESET_ADDR_HI_BASEADDR 0x4

#define VEND1_GLB_REG_CPU_CTRL		0xe
#define   VEND1_GLB_CPU_CTRL_MASK	GENMASK(4, 0)
#define   VEND1_GLB_CPU_CTRL_LED_POLARITY_MASK GENMASK(12, 8)
#define   VEND1_GLB_CPU_CTRL_LED_POLARITY(_n) FIELD_PREP(VEND1_GLB_CPU_CTRL_LED_POLARITY_MASK, \
							 BIT(_n))

#define VEND1_FW_START_ADDR		0x100
#define AN_STATES1_ADDR 0x8005
#define AN_STATES1_ARB_MASK	0xF000
#define AN_STATES1_ARB_OFST	12
#define LINK_GOOD 9

#define VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD 0x101
#define VEND1_GLB_REG_MDIO_INDIRECT_LOAD 0x102
#define VEND1_GLB_REG_MDIO_INDIRECT_STATUS 0x103

#define VEND1_PTP_CLK			0x142
#define   VEND1_PTP_CLK_EN		BIT(6)

/* 5 LED at step of 0x20
 * FE: Fast-Ethernet (10/100)
 * GE: Gigabit-Ethernet (1000)
 * NG: New-Generation (2500/5000/10000)
 */
#define VEND1_LED_REG(_n)		(0x1800 + ((_n) * 0x10))
#define   VEND1_LED_REG_A_EVENT		GENMASK(15, 11)
#define VEND1_LED_CONF			0x1881
#define   VEND1_LED_CONFG_BLINK		GENMASK(7, 0)

#define VEND1_SPEED_STATUS		0x4002
#define   VEND1_SPEED_MASK		GENMASK(7, 0)
#define   VEND1_SPEED_10000		FIELD_PREP_CONST(VEND1_SPEED_MASK, 0x3)
#define   VEND1_SPEED_5000		FIELD_PREP_CONST(VEND1_SPEED_MASK, 0x5)
#define   VEND1_SPEED_2500		FIELD_PREP_CONST(VEND1_SPEED_MASK, 0x9)
#define   VEND1_SPEED_1000		FIELD_PREP_CONST(VEND1_SPEED_MASK, 0x10)
#define   VEND1_SPEED_100		FIELD_PREP_CONST(VEND1_SPEED_MASK, 0x20)
#define   VEND1_SPEED_10		FIELD_PREP_CONST(VEND1_SPEED_MASK, 0x0)

#define VEND1_IPC_CMD			0x5801
#define   AEON_IPC_CMD_PARITY		BIT(15)
#define   AEON_IPC_CMD_SIZE		GENMASK(10, 6)
#define   AEON_IPC_CMD_OPCODE		GENMASK(5, 0)

#define IPC_CMD_NOOP			0x0  /* Do nothing */
#define IPC_CMD_INFO			0x1  /* Get Firmware Version */
#define IPC_CMD_SYS_CPU			0x2  /* SYS_CPU */
#define IPC_CMD_BULK_DATA		0xa  /* Pass bulk data in ipc registers. */
#define IPC_CMD_BULK_WRITE		0xc  /* Write bulk data to memory */
#define IPC_CMD_CFG_PARAM		0x1a /* Write config parameters to memory */
#define IPC_CMD_NG_TESTMODE		0x1b /* Set NG test mode and tone */
#define IPC_CMD_TEMP_MON		0x15 /* Temperature monitoring function */
#define IPC_CMD_SET_LED			0x23 /* Set led */

#define VEND1_IPC_STS			0x5802
#define   AEON_IPC_STS_PARITY		BIT(15)
#define   AEON_IPC_STS_SIZE		GENMASK(14, 10)
#define   AEON_IPC_STS_OPCODE		GENMASK(9, 4)
#define   AEON_IPC_STS_STATUS		GENMASK(3, 0)
#define   AEON_IPC_STS_STATUS_RCVD	FIELD_PREP_CONST(AEON_IPC_STS_STATUS, 0x1)
#define   AEON_IPC_STS_STATUS_PROCESS	FIELD_PREP_CONST(AEON_IPC_STS_STATUS, 0x2)
#define   AEON_IPC_STS_STATUS_SUCCESS	FIELD_PREP_CONST(AEON_IPC_STS_STATUS, 0x4)
#define   AEON_IPC_STS_STATUS_ERROR	FIELD_PREP_CONST(AEON_IPC_STS_STATUS, 0x8)
#define   AEON_IPC_STS_STATUS_BUSY	FIELD_PREP_CONST(AEON_IPC_STS_STATUS, 0xe)
#define   AEON_IPC_STS_STATUS_READY	FIELD_PREP_CONST(AEON_IPC_STS_STATUS, 0xf)

#define VEND1_IPC_DATA0			0x5808
#define VEND1_IPC_DATA1			0x5809
#define VEND1_IPC_DATA2			0x580a
#define VEND1_IPC_DATA3			0x580b
#define VEND1_IPC_DATA4			0x580c
#define VEND1_IPC_DATA5			0x580d
#define VEND1_IPC_DATA6			0x580e
#define VEND1_IPC_DATA7			0x580f
#define VEND1_IPC_DATA(_n)		(VEND1_IPC_DATA0 + (_n))

/* Sub command of CMD_INFO */
#define IPC_INFO_VERSION		0x1

/* Sub command of CMD_SYS_CPU */
#define IPC_SYS_CPU_REBOOT		0x3
#define IPC_SYS_CPU_IMAGE_OFST		0x4
#define IPC_SYS_CPU_IMAGE_CHECK		0x5
#define IPC_SYS_CPU_PHY_ENABLE		0x6

/* Sub command of CMD_CFG_PARAM */
#define IPC_CFG_PARAM_DIRECT		0x4

/* CFG DIRECT sub command */
#define IPC_CFG_PARAM_DIRECT_NG_PHYCTRL	0x1
#define IPC_CFG_PARAM_DIRECT_CU_AN	0x2
#define IPC_CFG_PARAM_DIRECT_SDS_PCS	0x3
#define IPC_CFG_PARAM_DIRECT_AUTO_EEE	0x4
#define IPC_CFG_PARAM_DIRECT_SDS_PMA	0x5
#define IPC_CFG_PARAM_DIRECT_DPC_RA	0x6
#define IPC_CFG_PARAM_DIRECT_DPC_PKT_CHK 0x7
#define IPC_CFG_PARAM_DIRECT_DPC_SDS_WAIT_ETH 0x8
#define IPC_CFG_PARAM_DIRECT_WDT	0x9
#define IPC_CFG_PARAM_DIRECT_SDS_RESTART_AN 0xa
#define IPC_CFG_PARAM_DIRECT_TEMP_MON	0xb
#define IPC_CFG_PARAM_DIRECT_WOL	0xc
#define IPC_CFG_PARAM_DIRECT_DPC_FSM_START	0x14

/* Sub command of CMD_CU_AN */
#define IPC_CFG_PARAM_DIRECT_CU_AN_RESTART  0xa
#define IPC_CFG_PARAM_DIRECT_CU_AN_TRD_SWAP  0xe

/* Sub command of CMD_TEMP_MON */
#define IPC_CMD_TEMP_MON_GET		0x4

#define IPC_CMD_CFG_DBGCMD 22
#define IPC_CMD_CFG_WBUF   24
#define IPC_CMD_CFG_POLL   23
#define IPC_CMD_CFG_RBUF   25

/* Sub command of CMD_DPC_FSM_START */
#define IPC_CFG_PARAM_DIRECT_DPC_FSM_START_DISABLE	0x0
#define IPC_CFG_PARAM_DIRECT_DPC_FSM_START_ENABLE	0x1

/* Sub command of CMD_DBGCMD */
#define IPC_DBGCMD_DPC 0x8b
/* as21xxx */
#define IPC_DPC_RA_SET_CFG 2
#define IPC_DPC_RA_GET_CFG 7
/* as22xxx */
#define IPC_DPC_SDS_SET_CFG 2
#define IPC_DPC_SDS_GET_CFG 3

#define IPC_DBGCMD_DP_PKT_DUMP 19
#define IPC_DP_DUMP_NUM 34
#define IPC_DP_DUMP_BYTES (IPC_DP_DUMP_NUM * 4)

#define AS2XXXX_MDIO_AN_C22		0xffe0

#define PHY_ID_AS21XXX_AN8831			0x75009410
#define PHY_ID_AS22XXX_AN8833			0x750094a1
/* AS21xxx ID Legend
 * AS21x1xxB1
 *     ^ ^^
 *     | |J: Supports SyncE/PTP
 *     | |P: No SyncE/PTP support
 *     | 1: Supports 2nd Serdes
 *     | 2: Not 2nd Serdes support
 *     0: 10G, 5G, 2.5G
 *     5: 5G, 2.5G
 *     2: 2.5G
 */
#define PHY_ID_AS21011JB1_AN8831		0x75009402
#define PHY_ID_AS21011PB1_AN8831		0x75009412
#define PHY_ID_AS21010JB1_AN8831		0x75009422
#define PHY_ID_AS21010PB1_AN8831		0x75009432
#define PHY_ID_AS21511JB1_AN8831		0x75009442
#define PHY_ID_AS21511PB1_AN8831		0x75009452
#define PHY_ID_AS21510JB1_AN8831		0x75009462
#define PHY_ID_AS21510PB1_AN8831		0x75009472
#define PHY_ID_AS21210JB1_AN8831		0x75009482
#define PHY_ID_AS21210PB1_AN8831		0x75009492
#define PHY_VENDOR_AEONSEMI		0x75009400

#define AEON_MAX_LEDS			5
#define AEON_IPC_DELAY			10000
#define AEON_IPC_TIMEOUT		(AEON_IPC_DELAY * 100)
#define AEON_IPC_SETTLE_US		200
#define AEON_IPC_DATA_NUM_REGISTERS	8
#define AEON_IPC_DATA_MAX		(AEON_IPC_DATA_NUM_REGISTERS * sizeof(u16))

#define AEON_BOOT_ADDR			0x1000
#define AEON_CPU_BOOT_ADDR		0x2000
#define AEON_CPU_CTRL_FW_LOAD		(BIT(4) | BIT(2) | BIT(1) | BIT(0))
#define AEON_CPU_CTRL_FW_START		BIT(0)
#define AEON_INDIRECT_BUSY_BIT		BIT(13)

#define AEON_BUSY_MAX_RETRY_CNT		5

#define FW_LOAD_TRY_NUM			2

/* Sub command of CMD_CFG_DBGCMD: the DPC FSM module and its start/stop ops */
#define IPC_CFG_FSM_DPC			0x8E
#define IPC_CFG_FSM_START		10
#define IPC_CFG_FSM_STOP		11

/* Nominal value of the PTP timers' norm_period registers -- the
 * per-clock-cycle increment when a timer runs at exactly nominal rate.
 * These must match what firmware's enable_ptp_ts() programs at link-up,
 * since adjfine scales from them: a mismatch would change the clock rate
 * even for scaled_ppm == 0. The ppm-to-register-value math stays here;
 * the register writes happen in firmware (CFG_PTP_ADJFINE, cfg_ptp.c).
 *
 * Above 1G only the PMA timer is adjusted. At 1G and 100M there is no PMA
 * timer, so the GLB timer and the TX/RX symbol timers are adjusted
 * directly; the symbol period is wider than 32 bits there.
 */
#define PTP_TIMER_CFG_NOMINAL_10G	0x14000000ULL
#define PTP_TIMER_CFG_NOMINAL_5G	0x28000000ULL
#define PTP_TIMER_CFG_NOMINAL_2P5G	0x50000000ULL
#define PTP_TIMER_CFG_NOMINAL_GLB	0x80000000ULL
#define PTP_SYM_CFG_NOMINAL_1G		0x100000000ULL
#define PTP_SYM_CFG_NOMINAL_100M	0xa00000000ULL

/* dbg_ifc module ID for CFG_PTP (dbg_ifc.h), and the six PTP subcommands
 * added there (cfg_ptp.h's X_CFG_PTP_CMDS, ordinals following the existing
 * CFG_PTP_ENABLE=0/CFG_PTP_MODE=1) -- one per ptp_as22xxx_()/_ts_work()
 * operation, keep in sync with cfg_ptp.h.
 */
#define AEON_DBG_MODULE_PTP		0xaf
#define AEON_DBG_PTP_ADJFINE		2
#define AEON_DBG_PTP_ADJTIME		3
#define AEON_DBG_PTP_GETTIME		4
#define AEON_DBG_PTP_SETTIME		5
#define AEON_DBG_PTP_TX_TS_READ		6
#define AEON_DBG_PTP_RX_TS_READ		7

/* Default poll budget for aeon_ipc_dbg_cmd(): comfortably covers a normal
 * (single dbg_runner tick) command.
 */
#define AEON_DBG_CMD_TIMEOUT_US_DEFAULT	50000

/* CFG_PTP_TX_TS_READ waits (non-blocking on the firmware side -- see
 * cfg_ptp.c's CFG_PTP_TX_TS_TIMEOUT_US) up to a full second in the worst
 * case for the TX event latch to land. Give the host-side poll loop enough
 * headroom to still be waiting when firmware finishes.
 */
#define AEON_DBG_PTP_TX_TS_TIMEOUT_US	800000

/* Records where the time inside the PHY's IPC path goes and dumps one
 * summary line every AEON_IPC_TM_PERIOD seconds, so the measurement
 * itself adds no console traffic to the path being measured.
 *
 * Counters are updated without locking: a lost update only skews the
 * statistics, which is acceptable for a diagnostic.
 */
#define AEON_IPC_TM_PERIOD	10

/* PTP class of a queued RX skb, stashed in skb->cb while it waits on
 * rx_queue -- the driver owns the skb (and its cb) from rxtstamp() until
 * netif_rx(). Same approach as dp83640's SKB_PTP_TYPE().
 */
#define AS22XXX_SKB_PTP_TYPE(__skb) (*(unsigned int *)((__skb)->cb))

enum as2xxxx_led_num {
	AEON_LED0 = 0,
	AEON_LED1,
	AEON_LED2,
	AEON_LED3,
	AEON_LED4,
};

#define AEON_MEM_DEFAULT_ADDR (0x300100 >> 1)
#define MEM_WORD_SIZE 4
#define MAX_WDATA_SIZE 16


#define MDIO_CLOCK_REG 0x20c
#define MDIO_CLK_MASK 0x0f00
#define CLK_VALUE 0x0100
#define CLK_VALUE_16 0x0f00
#define phydev_dev(_dev) (&_dev->mdio.dev)
#define IPC_NB_OPCODE 0x6
#define IPC_PAYLOAD_NB 0x5
#define CFG_CU_AN	2
#define IPC_CMD_CU_AN_GET_MS_CFG 0xf /* Sub-command of CFG_CU_AN. */
#define IPC_CMD_CFG_DIRECT 0x4 /* Sub-command of IPC_CMD_CFG_PARAM, configure parameters of AN, DPC, phy_ctrl. */

/* Register addresses and fields */
/* Registers used in MDIO boot */
#define AEON_REG_ADDR_OFFSET 0xEA000000
#define AN_REG_GIGA_STD_STATUS_BASEADDR (AEON_REG_ADDR_OFFSET + 0xFFFC2)
#define IPC_CMD_BASEADDR (AEON_REG_ADDR_OFFSET + 0x3CB002)
#define IPC_STS_BASEADDR (AEON_REG_ADDR_OFFSET + 0x3CB004)
#define IPC_DATA0_BASEADDR (AEON_REG_ADDR_OFFSET + 0x3CB010)
#define IPC_CMD_PARITY 0x8000
#define IPC_TIMEOUT 2000000000
/**
 * Introduction of IPC status
 *
 * 16-bit register IPC_STS_BASEADDR is laid out as follows:
 * [1 bit parity][5 bits size][6 bits opcode][4 bits status]
 *
 * The following status indicates the last 4 bits above.
 */
#define IPC_STS_CMD_RCVD 0x1
#define IPC_STS_CMD_PROCESS 0x2
#define IPC_STS_CMD_SUCCESS 0x4
#define IPC_STS_CMD_ERROR 0x8
#define IPC_STS_SYS_BUSY 0xE
#define IPC_STS_SYS_READY 0xF
#define IPC_CMD_CU_AN_TOP_SPD 0xc /* Sub-command of CFG_CU_AN. */
#define MDI_CFG_CU_AN_RESTART 0xa /* Sub-command of CFG_CU_AN. */
#define IPC_PAYLOAD_SIZE 16
#define IPC_PAYLOAD_WORDS (IPC_PAYLOAD_SIZE / 2)
#define IPC_NB_OPCODE 0x6
#define IPC_PAYLOAD_NB 0x5
#define IPC_NB_STATUS 0x4
#define IPC_CMD_PARITY 0x8000
#define IPC_TIMEOUT 2000000000
/* IPC Layer functions */
static int param1 = 1;

#define MDI_CFG_SPD_T10 0x2
#define MDI_CFG_SPD_T100 0x4
#define MDI_CFG_SPD_T1G 0x8
#define MDI_CFG_SPD_T2P5G 0x10
#define MDI_CFG_SPD_T5G 0x20
#define MDI_CFG_SPD_T10G 0x40
#define LED_NUM 5
#define LED_PARAM 7

#define LED_POLARITY_OFF 0x0
#define LED_BLINK_RATE_15_625Hz 0x1
#define LED_BLINK_RATE_7_8125Hz 0x2
#define LED_BLINK_RATE_3_9063Hz 0x3
#define LED_BLINK_RATE_1_9531Hz 0x4
#define LED_BLINK_RATE_0_97656Hz 0x5
#define LED_BLINK_RATE_0_48828Hz 0x6

enum as2xxxx_led_event {
	VEND1_LED_REG_A_EVENT_ON_10 = 0x0,
	VEND1_LED_REG_A_EVENT_ON_100,
	VEND1_LED_REG_A_EVENT_ON_1000,
	VEND1_LED_REG_A_EVENT_ON_2500,
	VEND1_LED_REG_A_EVENT_ON_5000,
	VEND1_LED_REG_A_EVENT_ON_10000,
	VEND1_LED_REG_A_EVENT_ON_FE_GE,
	VEND1_LED_REG_A_EVENT_ON_NG,
	VEND1_LED_REG_A_EVENT_ON_FULL_DUPLEX,
	VEND1_LED_REG_A_EVENT_ON_COLLISION,
	VEND1_LED_REG_A_EVENT_BLINK_TX,
	VEND1_LED_REG_A_EVENT_BLINK_RX,
	VEND1_LED_REG_A_EVENT_BLINK_ACT,
	VEND1_LED_REG_A_EVENT_ON_LINK,
	VEND1_LED_REG_A_EVENT_ON_LINK_BLINK_ACT,
	VEND1_LED_REG_A_EVENT_ON_LINK_BLINK_RX,
	VEND1_LED_REG_A_EVENT_ON_FE_GE_BLINK_ACT,
	VEND1_LED_REG_A_EVENT_ON_NG_BLINK_ACT,
	VEND1_LED_REG_A_EVENT_ON_NG_BLINK_FE_GE,
	VEND1_LED_REG_A_EVENT_ON_FD_BLINK_COLLISION,
	VEND1_LED_REG_A_EVENT_ON,
	VEND1_LED_REG_A_EVENT_OFF,
	VEND1_LED_REG_A_EVENT_ON_10G_BLINK_10G_ACT,
	VEND1_LED_REG_A_EVENT_ON_NON_10G_BLINK_NON_10G_ACT,
	VEND1_LED_REG_A_EVENT_ON_10G_1G_BLINK_10G_1G_ACT,
	VEND1_LED_REG_A_EVENT_ON_10G_1G_100M_BLINK_10G_1G_100M_ACT,
};

struct as2xxxx_led_pattern_info {
	unsigned int pattern;
	u16 val;
};

struct as2xxxx_led_map_info {
	u16 mode;
	u16 map;
};

enum as2xxxx_driver_event {
	LED_MODE_OFF = 0x0,
	LED_ON_NG_BLINK_ACT,
	LED_ON_FE_GE_BLINK_ACT,
	LED_LINK_EST,
	LED_TX_RX_ACT,
	LED_LINK_EST_BLINK_ACT,
	LED_ON_NG_BLINK_FE_GE,
	LED_ON_FE_GE,
	LED_ON_NG,
	LED_ON_FD,
	LED_ON_COLL,
	LED_TX_ACT,
	LED_RX_ACT,
	LED_ON_2P5G,
	LED_ON_1000BT,
	LED_ON_5G,
	LED_LINK_EST_BLINK_RX,
	LED_ON_100TX,
	LED_ON_10BT,
	LED_ON_10G,
	LED_ON_FD_BLINK_COLL,
	LED_MODE_ON,
	LED_ON_10G_BLINK_10G_ACT = 0x17,
	LED_ON_NON_10G_BLINK_NON_10G_ACT,
	LED_ON_10G_1G_BLINK_10G_1G_ACT = 0x19,
	LED_ON_10G_1G_100M_BLINK_10G_1G_100M_ACT = 0x1A,
};

static struct as2xxxx_led_map_info as2xxxx_led_map[] = {
	{
		.mode = LED_ON_10BT,
		.map = VEND1_LED_REG_A_EVENT_ON_10
	},
	{
		.mode = LED_ON_100TX,
		.map = VEND1_LED_REG_A_EVENT_ON_100
	},
	{
		.mode = LED_ON_1000BT,
		.map = VEND1_LED_REG_A_EVENT_ON_1000
	},
	{
		.mode = LED_ON_2P5G,
		.map = VEND1_LED_REG_A_EVENT_ON_2500
	},
	{
		.mode = LED_ON_5G,
		.map = VEND1_LED_REG_A_EVENT_ON_5000
	},
	{
		.mode = LED_ON_10G,
		.map = VEND1_LED_REG_A_EVENT_ON_10000
	},
	{
		.mode = LED_ON_FE_GE,
		.map = VEND1_LED_REG_A_EVENT_ON_FE_GE
	},
	{
		.mode = LED_ON_NG,
		.map = VEND1_LED_REG_A_EVENT_ON_NG
	},
	{
		.mode = LED_ON_FD,
		.map = VEND1_LED_REG_A_EVENT_ON_FULL_DUPLEX
	},
	{
		.mode = LED_ON_COLL,
		.map = VEND1_LED_REG_A_EVENT_ON_COLLISION
	},
	{
		.mode = LED_TX_ACT,
		.map = VEND1_LED_REG_A_EVENT_BLINK_TX
	},
	{
		.mode = LED_RX_ACT,
		.map = VEND1_LED_REG_A_EVENT_BLINK_RX
	},
	{
		.mode = LED_TX_RX_ACT,
		.map = VEND1_LED_REG_A_EVENT_BLINK_ACT
	},
	{
		.mode = LED_LINK_EST,
		.map = VEND1_LED_REG_A_EVENT_ON_LINK
	},
	{
		.mode = LED_LINK_EST_BLINK_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_LINK_BLINK_ACT
	},
	{
		.mode = LED_LINK_EST_BLINK_RX,
		.map = VEND1_LED_REG_A_EVENT_ON_LINK_BLINK_RX
	},
	{
		.mode = LED_ON_FE_GE_BLINK_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_FE_GE_BLINK_ACT
	},
	{
		.mode = LED_ON_NG_BLINK_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_NG_BLINK_ACT
	},
	{
		.mode = LED_ON_NG_BLINK_FE_GE,
		.map = VEND1_LED_REG_A_EVENT_ON_NG_BLINK_FE_GE
	},
	{
		.mode = LED_ON_FD_BLINK_COLL,
		.map = VEND1_LED_REG_A_EVENT_ON_FD_BLINK_COLLISION
	},
	{
		.mode = LED_MODE_ON,
		.map = VEND1_LED_REG_A_EVENT_ON
	},
	{
		.mode = LED_MODE_OFF,
		.map = VEND1_LED_REG_A_EVENT_OFF
	},
	{
		.mode = LED_ON_NG_BLINK_ACT,
		.map = VEND1_LED_REG_A_EVENT_BLINK_RX
	},
	{
		.mode = LED_ON_10G_BLINK_10G_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_10G_BLINK_10G_ACT
	},
	{
		.mode = LED_ON_NON_10G_BLINK_NON_10G_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_NON_10G_BLINK_NON_10G_ACT
	},
	{
		.mode = LED_ON_10G_1G_BLINK_10G_1G_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_10G_1G_BLINK_10G_1G_ACT
	},
	{
		.mode = LED_ON_10G_1G_100M_BLINK_10G_1G_100M_ACT,
		.map = VEND1_LED_REG_A_EVENT_ON_10G_1G_100M_BLINK_10G_1G_100M_ACT
	},
};
static struct as2xxxx_led_pattern_info as2xxxx_led_supported_pattern[] = {
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10),
		.val = VEND1_LED_REG_A_EVENT_ON_10
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_100),
		.val = VEND1_LED_REG_A_EVENT_ON_100
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_1000),
		.val = VEND1_LED_REG_A_EVENT_ON_1000
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_2500),
		.val = VEND1_LED_REG_A_EVENT_ON_2500
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_5000),
		.val = VEND1_LED_REG_A_EVENT_ON_5000
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10000),
		.val = VEND1_LED_REG_A_EVENT_ON_10000
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK),
		.val = VEND1_LED_REG_A_EVENT_ON_LINK
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_LINK_1000),
		.val = VEND1_LED_REG_A_EVENT_ON_FE_GE
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_2500) |
			   BIT(TRIGGER_NETDEV_LINK_5000) |
			   BIT(TRIGGER_NETDEV_LINK_10000),
		.val = VEND1_LED_REG_A_EVENT_ON_NG
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_FULL_DUPLEX),
		.val = VEND1_LED_REG_A_EVENT_ON_FULL_DUPLEX
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_TX),
		.val = VEND1_LED_REG_A_EVENT_BLINK_TX
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_BLINK_RX
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_BLINK_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_LINK_2500) |
			   BIT(TRIGGER_NETDEV_LINK_5000) |
			   BIT(TRIGGER_NETDEV_LINK_10000),
		.val = VEND1_LED_REG_A_EVENT_ON_LINK
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_LINK_2500) |
			   BIT(TRIGGER_NETDEV_LINK_5000) |
			   BIT(TRIGGER_NETDEV_LINK_10000) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_LINK_BLINK_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_LINK_2500) |
			   BIT(TRIGGER_NETDEV_LINK_5000) |
			   BIT(TRIGGER_NETDEV_LINK_10000) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_LINK_BLINK_RX
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_FE_GE_BLINK_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_2500) |
			   BIT(TRIGGER_NETDEV_LINK_5000) |
			   BIT(TRIGGER_NETDEV_LINK_10000) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_NG_BLINK_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10000) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_10G_BLINK_10G_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_LINK_2500) |
			   BIT(TRIGGER_NETDEV_LINK_5000) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_NON_10G_BLINK_NON_10G_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10000) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_10G_1G_BLINK_10G_1G_ACT
	},
	{
		.pattern = BIT(TRIGGER_NETDEV_LINK_10000) |
			   BIT(TRIGGER_NETDEV_LINK_1000) |
			   BIT(TRIGGER_NETDEV_LINK_100) |
			   BIT(TRIGGER_NETDEV_TX) |
			   BIT(TRIGGER_NETDEV_RX),
		.val = VEND1_LED_REG_A_EVENT_ON_10G_1G_100M_BLINK_10G_1G_100M_ACT
	},
};

u16 custome_cfg[LED_PARAM] = {LED_LINK_EST, LED_LINK_EST_BLINK_ACT, LED_LINK_EST,
	LED_TX_RX_ACT, LED_LINK_EST_BLINK_ACT, LED_POLARITY_OFF, LED_BLINK_RATE_3_9063Hz};
EXPORT_SYMBOL(custome_cfg);

/* List of PTP clocks, one per MDIO bus, shared by all the AS22xxx PHYs
 * on that bus.
 */
static LIST_HEAD(aeon_ptp_clocks);
static DEFINE_MUTEX(aeon_ptp_clocks_lock);
static int aeon_chosen_phy = -1;
static struct aeon_ipc_timing aeon_ipc_tm;

/* as21xxx patch start */
static void as21xxx_mdio_patch(struct phy_device *phydev)
{
	struct device *dev = &phydev->mdio.dev;
	struct mii_bus *bus = phydev->mdio.bus;

	if (!bus) {
		dev_err(dev, "MDIO bus is NULL\n");
		return;
	}

	mutex_lock(&bus->mdio_lock);
	__mdiobus_c45_write(bus, 30, 0x1, 0x1, 0x1);
	mutex_unlock(&bus->mdio_lock);
}
/* as21xxx patch end */

static void aeon_cu_an_restart(struct phy_device *phydev);
static void aeon_cu_an_set_top_spd(unsigned short top_spd, struct phy_device *phydev);

int aeon_cl45_read(struct phy_device *phydev, int dev_addr,
		   unsigned int phy_reg)
{
	int data;

	data = phy_read_mmd(phydev, dev_addr, phy_reg);
	/* as21xxx patch start */
	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
		as21xxx_mdio_patch(phydev);
	/* as21xxx patch end */

	return data;
}

void aeon_cl45_write(struct phy_device *phydev, int dev_addr,
		    unsigned int phy_reg, unsigned short val)
{
	phy_write_mmd(phydev, dev_addr, phy_reg, val);
}

static int aeon_phy_modify_mmd(struct phy_device *phydev, int devad, u32 regnum, u16 mask, u16 set)
{
	int ret = 0;
	u16 val = 0;

	ret = aeon_cl45_read(phydev, devad, regnum);
	if (ret < 0)
		return ret;

	val = (u16)ret;
	val = (val & ~mask) | set;
	ret = phy_write_mmd(phydev, devad, regnum, val);

	return ret;
}

static int aeon_phy_set_bits_mmd(struct phy_device *phydev, int devad, u32 regnum, u16 value)
{
	int ret = 0;
	u16 val = 0;

	ret = aeon_cl45_read(phydev, devad, regnum);
	if (ret < 0)
		return ret;

	val = (u16)ret;
	val |= value;
	ret = phy_write_mmd(phydev, devad, regnum, val);

	return ret;
}

static int aeon_phy_clear_bits_mmd(struct phy_device *phydev, int devad,
				   u32 regnum, u16 value)
{
	int ret = 0;
	u16 val = 0;

	ret = aeon_cl45_read(phydev, devad, regnum);
	if (ret < 0)
		return ret;
	val = (u16)ret;
	val = (val & ~value) | 0;
	ret = phy_write_mmd(phydev, devad, regnum, val);

	return ret < 0 ? ret : 0;
}

#ifdef AEON_FW_VERIFY_SUPPORT
static int aeon_firmware_read(struct phy_device *phydev, u32 start_addr, size_t size, u8 *buf)
{
	int ret, i, cnt = 0, val;
	size_t full_u16 = size / 2;
	size_t tail_byte = size % 2;

	if (!buf || size == 0) {
		phydev_err(phydev, "firmware data buffer invalid!\n");
		return -EINVAL;
	}

	ret = aeon_phy_modify_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL,
				 VEND1_GLB_CPU_CTRL_MASK, AEON_CPU_CTRL_FW_LOAD);
	if (ret)
		return ret;

	ret = phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_FW_START_ADDR,
				start_addr);
	if (ret)
		return ret;

	/* READ_AUTO_INCR */
	ret = aeon_phy_modify_mmd(phydev, MDIO_MMD_VEND1,
				 VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD,
				 0xfffc, 0x4000);
	if (ret)
		return ret;

	while (cnt < AEON_BUSY_MAX_RETRY_CNT) {
		val = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD);
		if (val < 0) {
			phydev_err(phydev, "Read indirect addrcmd register failed, ret=%d\n", val);
			return val;
		}

		if (!(val & AEON_INDIRECT_BUSY_BIT))
			break;

		phydev_err(phydev, "MDIO indirect busy, status=0x%04x, retry %d/%d\n",
			   val, cnt + 1, AEON_BUSY_MAX_RETRY_CNT);
		usleep_range(1000, 2000);
		cnt++;
	}

	if (cnt >= AEON_BUSY_MAX_RETRY_CNT) {
		phydev_err(phydev, "MDIO indirect wait timeout after %d retries\n",
			   AEON_BUSY_MAX_RETRY_CNT);
		return -EINVAL;
	}

	/* Firmware is always aligned to u16 */
	for (i = 0; i < full_u16 * 2; i += 2) {
		val = aeon_cl45_read(phydev, MDIO_MMD_VEND1,
					VEND1_GLB_REG_MDIO_INDIRECT_LOAD);
		if (val < 0) {
			phydev_err(phydev, "firmware data %d read err: %d\n", i, val);
			return val;
		}

		buf[i]     = val & 0x00ff;
		buf[i + 1] = (val >> 8) & 0x00ff;
	}

	/* Handle single trailing byte (odd length) */
	if (tail_byte) {
		val = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_MDIO_INDIRECT_LOAD);
		if (val < 0) {
			phydev_err(phydev, "firmware tail byte read err: %d\n", val);
			return val;
		}
		buf[full_u16 * 2] = val & 0xff;
	}

	return 0;
}

static int aeon_verify_firmware_image(struct phy_device *phydev, const u8 *fw_data, size_t fw_size, u32 boot_base)
{
	int ret;
	size_t i, mismatch_cnt = 0;
	u8 *mem_read_buf;

	/* Check input firmware buffer validity */
	if (!fw_data || fw_size == 0) {
		phydev_err(phydev, "firmware data buffer invalid!\n");
		return -EINVAL;
	}

	/* Allocate buffer to store image data read from PHY internal memory */
	mem_read_buf = kmalloc(fw_size, GFP_KERNEL);
	if (!mem_read_buf)
		return -ENOMEM;

	/* Read full boot memory region from PHY via MDIO indirect access */
	ret = aeon_firmware_read(phydev, boot_base, fw_size, mem_read_buf);
	if (ret < 0) {
		phydev_err(phydev, "read memory failed, ret=%d\n", ret);
		kfree(mem_read_buf);
		return ret;
	}

	/* Byte-by-byte comparison, identical to zip(f_data, mem_data) loop in Python */
	for (i = 0; i < fw_size; i++) {
		if (fw_data[i] != mem_read_buf[i])
			mismatch_cnt++;
	}

	/* Print final verification result */
	if (mismatch_cnt == 0) {
		phydev_info(phydev, "CPU image verified successfully.\n");
		ret = 0;
	} else {
		phydev_err(phydev, "CPU image verification failed, total mismatches: %zu\n", mismatch_cnt);
		ret = -EIO;
	}

	kfree(mem_read_buf);
	return ret;
}
#endif

static int aeon_firmware_boot(struct phy_device *phydev, const u8 *data,
			      size_t size)
{
	int i, ret;
	int val, cnt = 0;
	size_t remain;
	size_t full_u16_cnt = size / 2;
	size_t tail_byte = size % 2;

	ret = aeon_phy_modify_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL,
				  VEND1_GLB_CPU_CTRL_MASK, AEON_CPU_CTRL_FW_LOAD);
	if (ret)
		return ret;

	ret = phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_FW_START_ADDR,
			    AEON_BOOT_ADDR);
	if (ret)
		return ret;

	ret = aeon_phy_modify_mmd(phydev, MDIO_MMD_VEND1,
				  VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD,
				  0x3ffc, 0xc000);
	if (ret)
		return ret;

	while (cnt < AEON_BUSY_MAX_RETRY_CNT) {
		val = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD);
		if (val < 0) {
			phydev_err(phydev, "Read indirect addrcmd register failed, ret=%d\n", val);
			return val;
		}

		if (!(val & AEON_INDIRECT_BUSY_BIT))
			break;

		phydev_err(phydev, "MDIO indirect busy, status=0x%04x, retry %d/%d\n",
			   val, cnt + 1, AEON_BUSY_MAX_RETRY_CNT);
		usleep_range(1000, 2000);
		cnt++;
	}

	/* Firmware is always aligned to u16 */
	for (i = 0; i < full_u16_cnt * 2; i += 2) {
		val = data[i + 1] << 8 | data[i];

		ret = phy_write_mmd(phydev, MDIO_MMD_VEND1,
				    VEND1_GLB_REG_MDIO_INDIRECT_LOAD, val);
		if (ret)
			return ret;
	}

	/* Handle single trailing byte (odd length), high byte fill 0 */
	if (tail_byte) {
		val = data[full_u16_cnt * 2];
		ret = phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_MDIO_INDIRECT_LOAD, val);
		if (ret < 0)
			return ret;
	}

	/* Pad zero to complete 4-byte hardware word
	 * Target memory is empty before firmware load, no original data to preserve
	 */
	remain = (size + tail_byte) % MEM_WORD_SIZE;
	if (remain != 0) {
		ret = phy_write_mmd(phydev, MDIO_MMD_VEND1,
				    VEND1_GLB_REG_MDIO_INDIRECT_LOAD, 0);
		if (ret < 0) {
			phydev_err(phydev, "Pad zero register write failed, ret=%d\n", ret);
			return ret;
		}
	}

#ifdef AEON_FW_VERIFY_SUPPORT
	/* Verify written memory against original firmware buffer */
	ret = aeon_verify_firmware_image(phydev, data, size, AEON_BOOT_ADDR);
	if (ret < 0)
		return -EIO; /* Mark mismatch as IO error for retry trigger */
#endif

	ret = phy_write_mmd(phydev, MDIO_MMD_VEND1,
			    VEND1_GLB_REG_CPU_RESET_ADDR_LO_BASEADDR,
			    lower_16_bits(AEON_CPU_BOOT_ADDR));
	if (ret)
		return ret;

	ret = phy_write_mmd(phydev, MDIO_MMD_VEND1,
			    VEND1_GLB_REG_CPU_RESET_ADDR_HI_BASEADDR,
			    upper_16_bits(AEON_CPU_BOOT_ADDR));
	if (ret)
		return ret;

	return aeon_phy_modify_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL,
				   VEND1_GLB_CPU_CTRL_MASK, AEON_CPU_CTRL_FW_START);
}

static int aeon_firmware_load(struct phy_device *phydev)
{
	struct device *dev = &phydev->mdio.dev;
	const struct firmware *fw;
	const char *fw_name = NULL;
	int ret;

	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
		fw_name = AS21XXX_FW_BIN;
	else if (phydev->phy_id == PHY_ID_AS22XXX_AN8833)
		fw_name = AS22XXX_FW_BIN;

	if (!fw_name) {
		phydev_err(phydev, "unsupported phy_id 0x%08x\n", phydev->phy_id);
		return -ENODEV;
	}

	ret = request_firmware(&fw, fw_name, dev);
	if (ret) {
		phydev_err(phydev, "failed to find FW file %s (%d)\n",
			   fw_name, ret);
		return ret;
	}

	ret = aeon_firmware_boot(phydev, fw->data, fw->size);

	release_firmware(fw);

	msleep(600);

	return ret;
}

static bool aeon_ipc_ready(u16 val, bool parity_status)
{
	u16 status;

	if (FIELD_GET(AEON_IPC_STS_PARITY, val) != parity_status)
		return false;

	status = val & AEON_IPC_STS_STATUS;

	return status == AEON_IPC_STS_STATUS_SUCCESS;
}

static int aeon_ipc_wait_cmd(struct phy_device *phydev, bool parity_status)
{
	u16 val;

	/* Exit condition logic:
	 * - Wait for parity bit equal
	 * - Wait for status success, error OR ready
	 */
	return read_poll_timeout(aeon_cl45_read, val, aeon_ipc_ready(val, parity_status), AEON_IPC_DELAY,
				 AEON_IPC_TIMEOUT, false, phydev, MDIO_MMD_VEND1, VEND1_IPC_STS);
}

static int aeon_ipc_send_cmd(struct phy_device *phydev,
			     struct as2xxxx_priv *priv,
			     u16 cmd, u16 *ret_sts)
{
	bool curr_parity;
	ktime_t t0;
	int ret;

	/* The IPC sync by using a single parity bit.
	 * Each CMD have alternately this bit set or clear
	 * to understand correct flow and packet order.
	 */
	curr_parity = priv->parity_status;
	if (priv->parity_status)
		cmd |= AEON_IPC_CMD_PARITY;

	/* Always update parity for next packet */
	priv->parity_status = !priv->parity_status;

	ret = phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_IPC_CMD, cmd);
	if (ret)
		return ret;

	aeon_ipc_tm.msgs++;

	/* With no ret_sts the completion of this command is never observed:
	 * it is the throwaway first NOOP of aeon_ipc_sync_parity(). Keep the
	 * full settle there -- firmware has to pick the command up before the
	 * next write to VEND1_IPC_CMD overwrites it, and there is no
	 * handshake to tell us when it did.
	 */
	t0 = ktime_get();
	if (!ret_sts) {
		usleep_range(AEON_IPC_DELAY, AEON_IPC_DELAY + 5000);
		aeon_ipc_tm.sleep_ns += ktime_to_ns(ktime_sub(ktime_get(), t0));
		return 0;
	}

	/* Otherwise let the status handshake below do the waiting. The parity
	 * bit only flips once firmware has processed this very command, so
	 * polling early is safe -- and the wait then lands in the poll
	 * counter, where the real firmware latency is visible.
	 */
	usleep_range(AEON_IPC_SETTLE_US, 2 * AEON_IPC_SETTLE_US);
	aeon_ipc_tm.sleep_ns += ktime_to_ns(ktime_sub(ktime_get(), t0));

	t0 = ktime_get();
	ret = aeon_ipc_wait_cmd(phydev, curr_parity);
	aeon_ipc_tm.poll_ns += ktime_to_ns(ktime_sub(ktime_get(), t0));
	if (ret)
		return ret;

	ret = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_IPC_STS);
	if (ret < 0)
		return ret;

	*ret_sts = ret;
	if ((*ret_sts & AEON_IPC_STS_STATUS) != AEON_IPC_STS_STATUS_SUCCESS)
		return -EINVAL;

	return 0;
}

/* If data is NULL, return 0 or negative error.
 * If data not NULL, return number of Bytes received from IPC or
 * a negative error.
 */
static int aeon_ipc_send_msg(struct phy_device *phydev,
			     u16 opcode, u16 *data, unsigned int data_len,
			     u16 *ret_data, unsigned int ret_data_len)
{
	struct as2xxxx_priv *priv = phydev->priv;
	unsigned int ret_size, reg_cnt;
	u16 cmd, ret_sts;
	ktime_t t0;
	int ret;
	int i;

	if (!priv)
		return -EINVAL;

	mutex_lock(&priv->ipc_lock);

	/* IPC have a max of 8 register to transfer data,
	 * make sure we never exceed this.
	 */
	if (data_len > AEON_IPC_DATA_NUM_REGISTERS) {
		ret = -EINVAL;
		goto out;
	}

	if (data && data_len > 0) {
		for (i = 0; i < data_len; i++) {
			ret = phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_IPC_DATA(i),
					    data[i]);
			if (ret < 0)
				goto out;
		}
	}

	cmd = FIELD_PREP(AEON_IPC_CMD_SIZE, data_len * sizeof(unsigned short)) |
	      FIELD_PREP(AEON_IPC_CMD_OPCODE, opcode);

	ret = aeon_ipc_send_cmd(phydev, priv, cmd, &ret_sts);
	if (ret) {
		phydev_dbg(phydev, "failed to send ipc msg for %x: %d\n",
			   opcode, ret);
		goto out;
	}

	if (!ret_data)
		goto out;

	if ((ret_sts & AEON_IPC_STS_STATUS) == AEON_IPC_STS_STATUS_ERROR) {
		ret = -EINVAL;
		goto out;
	}

	/* Prevent IPC from stack smashing the kernel.
	 * We can't trust IPC to return a good value and we always
	 * preallocate space for 16 Bytes.
	 */
	ret_size = FIELD_GET(AEON_IPC_STS_SIZE, ret_sts);
	if (ret_size > AEON_IPC_DATA_MAX) {
		ret = -EINVAL;
		goto out;
	}

	reg_cnt = DIV_ROUND_UP(ret_size, sizeof(u16));
	if (reg_cnt > ret_data_len) {
		ret = -EINVAL;
		goto out;
	}

	/* Read data from IPC data register for ret_size value from IPC */
	for (i = 0; i < reg_cnt; i++) {
		ret = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_IPC_DATA(i));
		if (ret < 0)
			goto out;

		ret_data[i] = ret;
	}

	ret = ret_size;

out:
	mutex_unlock(&priv->ipc_lock);
	aeon_ipc_tm.smsgs++;
	aeon_ipc_tm.msg_ns += ktime_to_ns(ktime_sub(ktime_get(), t0));

	return ret;
}

static int aeon_ipc_noop(struct phy_device *phydev,
			 struct as2xxxx_priv *priv, u16 *ret_sts)
{
	u16 cmd;

	cmd = FIELD_PREP(AEON_IPC_CMD_SIZE, 0) |
	      FIELD_PREP(AEON_IPC_CMD_OPCODE, IPC_CMD_NOOP);

	return aeon_ipc_send_cmd(phydev, priv, cmd, ret_sts);
}

/* Logic to sync parity bit with IPC.
 * We send 2 NOP cmd with same partity and we wait for IPC
 * to handle the packet only for the second one. This way
 * we make sure we are sync for every next cmd.
 */
static int aeon_ipc_sync_parity(struct phy_device *phydev,
				struct as2xxxx_priv *priv)
{
	u16 ret_sts = 0;
	int ret = -EINVAL;
	int cnt = 0;

	do {
		mutex_lock(&priv->ipc_lock);

		/* Reset packet parity */
		priv->parity_status = true;

		/* Send NOP with no parity */
		aeon_ipc_noop(phydev, priv, NULL);

		/* Reset packet parity */
		priv->parity_status = false;

		/* Send second NOP with no parity */
		ret = aeon_ipc_noop(phydev, priv, &ret_sts);

		mutex_unlock(&priv->ipc_lock);

		if (ret == 0)
			break;

		cnt++;
		usleep_range(10000, 11000);
	} while (cnt < 5);

	/* We expect to return 0 */
	if (ret != 0)
		return ret;

	if ((ret_sts & AEON_IPC_STS_STATUS) != AEON_IPC_STS_STATUS_SUCCESS) {
		phydev_err(phydev, "Invalid IPC status on sync parity: %x\n",
			   ret_sts);
		return -EINVAL;
	}

	return 0;
}

static int aeon_ipc_get_fw_version(struct phy_device *phydev)
{
	u16 ret_data[AEON_IPC_DATA_NUM_REGISTERS] = {0}, data[1];
	char fw_version[AEON_IPC_DATA_MAX + 1] = {0};
	int ret;

	data[0] = IPC_INFO_VERSION;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_INFO, data,
				ARRAY_SIZE(data), ret_data, AEON_IPC_DATA_NUM_REGISTERS);
	if (ret < 0)
		return ret;

	/* Make sure FW version is NULL terminated */
	memcpy(fw_version, ret_data, ret);
	fw_version[AEON_IPC_DATA_MAX] = '\0';

	phydev_info(phydev, "Firmware Version: %s\n", fw_version);

	return 0;
}

static int aeon_ipc_set_led_cfg(unsigned short led0, unsigned short led1,
				unsigned short led2, unsigned short led3,
				unsigned short led4, unsigned short polarity,
				unsigned short blink, struct phy_device *phydev)
{
	int ret;
	u16 cfg[7] = {
		led0, led1, led2, led3, led4, polarity, blink
	};

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret)
		return ret;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_SET_LED, cfg, ARRAY_SIZE(cfg), NULL, 0);

	return ret < 0 ? ret : 0;
}

static int aeon_config_led(struct phy_device *phydev)
{
	return aeon_ipc_set_led_cfg(custome_cfg[0], custome_cfg[1], custome_cfg[2],
				    custome_cfg[3], custome_cfg[4],
				    custome_cfg[5], custome_cfg[6], phydev);
}

static int aeon_dpc_ra_enable(struct phy_device *phydev)
{
	u16 data[2];
	int cnt = 0;
	int ret = 0;

	do {
		data[0] = IPC_CFG_PARAM_DIRECT;
		data[1] = IPC_CFG_PARAM_DIRECT_DPC_RA;
		ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_PARAM, data,
					ARRAY_SIZE(data), NULL, 0);
		if (ret == 0)
			break;

		cnt++;
		usleep_range(10000, 11000);
	} while (cnt < 5);

	return ret;
}

static int as2xxxx_start_stop_dpc_fsm(struct phy_device *phydev, u16 enable)
{
	unsigned short data[3] = { 0 };

	data[0] = IPC_CFG_PARAM_DIRECT;
	data[1] = IPC_CFG_PARAM_DIRECT_DPC_FSM_START;
	data[2] = enable;

	return aeon_ipc_send_msg(phydev, IPC_CMD_CFG_PARAM,
				 data, ARRAY_SIZE(data), NULL, 0);
}

static int as2xxxx_restart_dpc_fsm(struct phy_device *phydev)
{
	int ret = 0;

	ret = as2xxxx_start_stop_dpc_fsm(phydev, IPC_CFG_PARAM_DIRECT_DPC_FSM_START_DISABLE);
	if (ret < 0)
		return ret;

	mdelay(20);

	ret = as2xxxx_start_stop_dpc_fsm(phydev, IPC_CFG_PARAM_DIRECT_DPC_FSM_START_ENABLE);
	return ret;
}

static int aeon_restart_an(struct phy_device *phydev)
{
	u16 data[3] = {0};

	data[0] = IPC_CFG_PARAM_DIRECT;
	data[1] = IPC_CFG_PARAM_DIRECT_CU_AN;
	data[2] = IPC_CFG_PARAM_DIRECT_CU_AN_RESTART;

	return aeon_ipc_send_msg(phydev, IPC_CMD_CFG_PARAM, data,
				 ARRAY_SIZE(data), NULL, 0);
}

static int as22xxx_ipc_set_trd_swap(struct phy_device *phydev, int enable, int value)
{
	u16 data[5] = {0};

	data[0] = IPC_CFG_PARAM_DIRECT;
	data[1] = IPC_CFG_PARAM_DIRECT_CU_AN;
	data[2] = IPC_CFG_PARAM_DIRECT_CU_AN_TRD_SWAP;
	data[3] = enable;
	data[4] = value;

	return aeon_ipc_send_msg(phydev, IPC_CMD_CFG_PARAM, data,
				 ARRAY_SIZE(data), NULL, 0);
}

static int as22xxx_set_trd_swap(struct phy_device *phydev)
{
	struct device_node *np = phydev->mdio.dev.of_node;
	u32 trd_swap_val;
	int ret = 0;

	if (of_property_read_u32(np, "trd-swap", &trd_swap_val) == 0) {
		phydev_info(phydev, "set trd-swap from dts: %d\n", trd_swap_val);

		ret = aeon_ipc_sync_parity(phydev, phydev->priv);
		if (ret)
			return ret;
		ret = as22xxx_ipc_set_trd_swap(phydev, 1, trd_swap_val & 1);
		if (ret)
			return ret;

		ret = aeon_ipc_sync_parity(phydev, phydev->priv);
		if (ret)
			return ret;
		ret = aeon_restart_an(phydev);
		if (ret)
			return ret;
	}

	return 0;
}

static int aeon_ipc_set_phy_enable_mode(unsigned short enable, struct phy_device *phydev)
{
	u16 cfg[2] = { IPC_SYS_CPU_PHY_ENABLE, enable };

	return aeon_ipc_send_msg(phydev, IPC_CMD_SYS_CPU, cfg, 2, NULL, 0);
}

static int aeon_phy_suspend(struct phy_device *phydev)
{
	int ret = 0;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret)
		return ret;

	return aeon_ipc_set_phy_enable_mode(0, phydev);
}

static int aeon_phy_resume(struct phy_device *phydev)
{
	int ret = 0;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret)
		return ret;

	return aeon_ipc_set_phy_enable_mode(1, phydev);
}

static int as21xxx_probe(struct phy_device *phydev)
{
	struct as2xxxx_priv *priv;
	int ret;

	priv = devm_kzalloc(&phydev->mdio.dev,
			    sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	phydev->priv = priv;

	ret = devm_mutex_init(&phydev->mdio.dev,
			      &priv->ipc_lock);
	if (ret)
		return ret;

	/* Even if PHY declare support for Clause 22 register,
	 * Clause 45 register should be used for ANEG configuration
	 * and restart. Clear the C22 bit for devices_in_package to
	 * force C45 generic OPs in generic PHY ANGE OPs.
	 */
	phydev->c45_ids.devices_in_package &= ~BIT(0);

	ret = aeon_ipc_sync_parity(phydev, priv);
	if (ret)
		return ret;

	ret = aeon_ipc_get_fw_version(phydev);
	if (ret)
		return ret;

	/* Enable PTP clk if not already Enabled */
	ret = aeon_phy_set_bits_mmd(phydev, MDIO_MMD_VEND1, VEND1_PTP_CLK,
				   VEND1_PTP_CLK_EN);
	if (ret)
		return ret;

	ret = aeon_config_led(phydev);
	if (ret)
		return ret;

	ret = aeon_dpc_ra_enable(phydev);
	if (ret)
		return ret;

	ret = as2xxxx_debugfs_init(phydev);
	if (ret)
		return ret;
	pr_info("as21xxx debugfs init ok!\n");

	return ret;
}

/* Fills in the nominal period of the timer adjfine drives directly (PMA
 * above 1G, GLB at 1G/100M) and, at 1G/100M only, the TX/RX symbol timer
 * period (*sym stays 0 above 1G). Speeds firmware doesn't timestamp
 * (10M, link down) get -EOPNOTSUPP rather than a guessed period, which
 * would otherwise be written straight into a running timer.
 */
static int as22xxx_ptp_timer_cfg_nominal(int speed, u64 *main, u64 *sym)
{
	*sym = 0;

	switch (speed) {
	case SPEED_10000:
		*main = PTP_TIMER_CFG_NOMINAL_10G;
		return 0;
	case SPEED_5000:
		*main = PTP_TIMER_CFG_NOMINAL_5G;
		return 0;
	case SPEED_2500:
		*main = PTP_TIMER_CFG_NOMINAL_2P5G;
		return 0;
	case SPEED_1000:
		*main = PTP_TIMER_CFG_NOMINAL_GLB;
		*sym = PTP_SYM_CFG_NOMINAL_1G;
		return 0;
	case SPEED_100:
		*main = PTP_TIMER_CFG_NOMINAL_GLB;
		*sym = PTP_SYM_CFG_NOMINAL_100M;
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

/* nominal * (scaled_ppm / 2^16) ppm. nominal is at most 0xa00000000 and
 * |scaled_ppm| at most max_adj (1953124 ppb) * 65536 / 1000, so the
 * product stays well inside s64.
 */
static u64 as22xxx_ptp_scale_period(u64 nominal, long scaled_ppm)
{
	s64 adj = div64_s64((s64)nominal * (s64)scaled_ppm,
			    65536LL * 1000000LL);

	return (u64)((s64)nominal + adj);
}

static void aeon_ipc_timing_report(struct phy_device *phydev)
{
	struct aeon_ipc_timing tm;

	if (!aeon_ipc_tm.next_report) {
		aeon_ipc_tm.next_report = jiffies + AEON_IPC_TM_PERIOD * HZ;
		return;
	}

	if (time_before(jiffies, aeon_ipc_tm.next_report))
		return;

	tm = aeon_ipc_tm;
	memset(&aeon_ipc_tm, 0, sizeof(aeon_ipc_tm));
	aeon_ipc_tm.next_report = jiffies + AEON_IPC_TM_PERIOD * HZ;

	phydev_dbg(phydev,
		   "ipc timing/%ds: msgs=%llu sleep=%llums poll=%llums | send_msg=%llu tot=%llums | ptp cmds=%llu tot=%llums max=%llums lock=%llums polls=%llu\n",
		   AEON_IPC_TM_PERIOD,
		   tm.msgs, div_u64(tm.sleep_ns, NSEC_PER_MSEC),
		   div_u64(tm.poll_ns, NSEC_PER_MSEC),
		   tm.smsgs, div_u64(tm.msg_ns, NSEC_PER_MSEC),
		   tm.cmds, div_u64(tm.cmd_ns, NSEC_PER_MSEC),
		   div_u64(tm.cmd_max_ns, NSEC_PER_MSEC),
		   div_u64(tm.lock_ns, NSEC_PER_MSEC),
		   tm.polls);
}

/* Generic firmware debug-interface: DBGCMD selects the module/subcommand
 * (module in the upper byte, subcommand in the lower byte -- see dbg_ifc.h's
 * module IDs on the firmware side), WBUF sends the request payload, POLL is
 * repeated until firmware's dbg_runner() marks the command done, and RBUF
 * (if the caller expects a response) reads the result payload back.
 *
 * timeout_us bounds how long we're willing to wait for firmware to mark the
 * command done. Firmware itself never blocks -- e.g. the PTP TX/RX timestamp
 * reads return "not done" and get re-invoked by firmware's own dbg_runner()
 * on its next tick while polling internally, so this timeout only needs to be
 * at least as large as whatever budget that command needs on the firmware
 * side.
 *
 * Note aeon_ipc_send_msg() takes both of its lengths as a count of u16
 * registers, not bytes, and reads a response back whenever ret_data is
 * non-NULL -- so the POLL/RBUF steps, which have no request payload, pass a
 * zero request length together with a non-NULL response buffer. It returns
 * the response length rather than 0, so every step is checked with "< 0".
 */
static int aeon_ipc_dbg_cmd(struct phy_device *phydev, u16 module_cmd,
			    const u16 *wbuf, unsigned int wbuf_words,
			    u16 *rbuf, unsigned int rbuf_words,
			    unsigned int timeout_us)
{
	u16 scratch[AEON_IPC_DATA_NUM_REGISTERS] = { };
	u16 poll_data[AEON_IPC_DATA_NUM_REGISTERS] = { };
	u16 data[3];
	unsigned long timeout;
	int ret;

	if (wbuf_words > AEON_IPC_DATA_NUM_REGISTERS ||
	    rbuf_words > AEON_IPC_DATA_NUM_REGISTERS)
		return -EINVAL;

	data[0] = module_cmd;
	data[1] = wbuf_words * sizeof(u16);
	data[2] = 0;
	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_DBGCMD,
				data, ARRAY_SIZE(data),
				scratch, AEON_IPC_DATA_NUM_REGISTERS);
	if (ret < 0)
		return ret;

	if (wbuf_words) {
		ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_WBUF,
					(u16 *)wbuf, wbuf_words,
					scratch, AEON_IPC_DATA_NUM_REGISTERS);
		if (ret < 0)
			return ret;
	}

	/* Poll until firmware's dbg_runner() marks the command done. The
	 * {done, rsize} payload it returns tells us whether there is any
	 * response data to fetch with RBUF below.
	 */
	timeout = jiffies + usecs_to_jiffies(timeout_us);
	do {
		aeon_ipc_tm.polls++;
		ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_POLL, NULL, 0,
					poll_data, ARRAY_SIZE(poll_data));
		if (ret < 0)
			return ret;
		if (poll_data[0])
			break;
		usleep_range(500, 1000);
	} while (time_before(jiffies, timeout));

	if (!poll_data[0]) {
		phydev_err(phydev, "dbg cmd 0x%04x timed out waiting for completion\n",
			   module_cmd);
		return -ETIMEDOUT;
	}

	if (!rbuf_words)
		return 0;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_RBUF, NULL, 0,
				scratch, AEON_IPC_DATA_NUM_REGISTERS);
	if (ret < 0)
		return ret;

	memcpy(rbuf, scratch, rbuf_words * sizeof(u16));

	return 0;
}

/* aeon_ipc_dbg_cmd()'s DBGCMD/WBUF/POLL/RBUF exchange is several separate
 * IPC messages, each individually serialized by priv->ipc_lock inside
 * aeon_ipc_send_msg() -- but that only protects one message at a time, not
 * the whole multi-message sequence. Two concurrent PTP commands could
 * interleave their DBGCMD/WBUF/POLL/RBUF messages and corrupt firmware's
 * single shared glb_dbg_dstore. priv->capture_lock holds across the entire
 * call to prevent that -- e.g. so as22xxx_rx_ts_work() and
 * ptp_as22xxx_gettime() can't race even though they hit different
 * CFG_PTP_* subcommands.
 */
static int aeon_ipc_dbg_ptp_cmd(struct phy_device *phydev, u16 subcmd,
				const u16 *wbuf, unsigned int wbuf_words,
				u16 *rbuf, unsigned int rbuf_words,
				unsigned int timeout_us)
{
	struct as2xxxx_priv *priv = phydev->priv;
	ktime_t t0, t1;
	u64 ns;
	int ret;

	t0 = ktime_get();
	mutex_lock(&priv->capture_lock);
	t1 = ktime_get();
	ret = aeon_ipc_dbg_cmd(phydev, (AEON_DBG_MODULE_PTP << 8) | subcmd,
			       wbuf, wbuf_words, rbuf, rbuf_words, timeout_us);
	mutex_unlock(&priv->capture_lock);

	ns = ktime_to_ns(ktime_sub(ktime_get(), t1));
	aeon_ipc_tm.lock_ns += ktime_to_ns(ktime_sub(t1, t0));
	aeon_ipc_tm.cmds++;
	aeon_ipc_tm.cmd_ns += ns;
	if (ns > aeon_ipc_tm.cmd_max_ns)
		aeon_ipc_tm.cmd_max_ns = ns;
	aeon_ipc_timing_report(phydev);

	return ret;
}

static void aeon_ipc_ptp_pack_ns_sec(u16 *buf, u32 ns, u64 sec)
{
	buf[0] = ns & 0xffff;
	buf[1] = (ns >> 16) & 0xffff;
	buf[2] = sec & 0xffff;
	buf[3] = (sec >> 16) & 0xffff;
	buf[4] = (sec >> 32) & 0xffff;
}

static void aeon_ipc_ptp_unpack_ns_sec(const u16 *buf, u32 *ns, u64 *sec)
{
	*ns = buf[0] | ((u32)buf[1] << 16);
	*sec = buf[2] | ((u64)buf[3] << 16) | ((u64)buf[4] << 32);
}

/* Each wrapper below is exactly one IPC round trip: firmware performs the
 * whole register sequence for that operation in a single CFG_PTP_* dbg_ifc
 * command.
 */
static int aeon_ipc_ptp_gettime(struct phy_device *phydev, u32 *ns, u64 *sec)
{
	u16 rbuf[5];
	int ret;

	ret = aeon_ipc_dbg_ptp_cmd(phydev, AEON_DBG_PTP_GETTIME, NULL, 0,
				   rbuf, ARRAY_SIZE(rbuf),
				   AEON_DBG_CMD_TIMEOUT_US_DEFAULT);
	if (ret)
		return ret;

	aeon_ipc_ptp_unpack_ns_sec(rbuf, ns, sec);

	return 0;
}

static int aeon_ipc_ptp_settime(struct phy_device *phydev, u32 ns, u64 sec,
				u32 *rb_ns, u64 *rb_sec)
{
	u16 wbuf[5];
	u16 rbuf[5];
	int ret;

	aeon_ipc_ptp_pack_ns_sec(wbuf, ns, sec);
	ret = aeon_ipc_dbg_ptp_cmd(phydev, AEON_DBG_PTP_SETTIME,
				   wbuf, ARRAY_SIZE(wbuf),
				   rbuf, ARRAY_SIZE(rbuf),
				   AEON_DBG_CMD_TIMEOUT_US_DEFAULT);
	if (ret)
		return ret;

	aeon_ipc_ptp_unpack_ns_sec(rbuf, rb_ns, rb_sec);

	return 0;
}

/* Payload is always 5 words: the 32-bit period of the directly adjusted
 * timer (PMA above 1G, GLB at 1G/100M), then the up-to-39-bit TX/RX
 * symbol period (0 above 1G, where firmware ignores it). Always send all
 * five: firmware's dbuf16[] is not cleared between dbg commands, so a
 * shorter payload would leave it reading stale words as the symbol period.
 */
static int aeon_ipc_ptp_adjfine(struct phy_device *phydev, u32 value, u64 sym)
{
	u16 wbuf[5] = {
		value & 0xffff,
		(value >> 16) & 0xffff,
		sym & 0xffff,
		(sym >> 16) & 0xffff,
		(sym >> 32) & 0xffff,
	};

	return aeon_ipc_dbg_ptp_cmd(phydev, AEON_DBG_PTP_ADJFINE,
				    wbuf, ARRAY_SIZE(wbuf), NULL, 0,
				    AEON_DBG_CMD_TIMEOUT_US_DEFAULT);
}

static int aeon_ipc_ptp_adjtime(struct phy_device *phydev, s64 delta)
{
	u16 wbuf[4] = {
		delta & 0xffff,
		(delta >> 16) & 0xffff,
		(delta >> 32) & 0xffff,
		(delta >> 48) & 0xffff,
	};

	return aeon_ipc_dbg_ptp_cmd(phydev, AEON_DBG_PTP_ADJTIME,
				    wbuf, ARRAY_SIZE(wbuf), NULL, 0,
				    AEON_DBG_CMD_TIMEOUT_US_DEFAULT);
}

/* ns comes back 0 if the TX/RX event latch never landed within firmware's
 * internal timeout -- the same "still 0" failure signal the driver checked
 * for when it did the polling itself.
 *
 * Firmware's dbg_dstore_s::dbuf16[] scratch buffer is a single instance
 * shared and reused across every dbg_ifc command, and is not cleared between
 * commands. cfg_ptp_ts_read() (cfg_ptp.c) uses dbuf16[0] as its "already
 * triggered the latch?" phase flag, so an explicit one-word zero payload has
 * to be sent here to guarantee that starts clean; leaving wbuf_words at 0
 * would skip the WBUF step entirely and let it read whatever a previous,
 * unrelated command left behind.
 */
static int aeon_ipc_ptp_tx_ts_read(struct phy_device *phydev, u32 *ns, u64 *sec)
{
	u16 wbuf[1] = { 0 };
	u16 rbuf[5];
	int ret;

	ret = aeon_ipc_dbg_ptp_cmd(phydev, AEON_DBG_PTP_TX_TS_READ,
				   wbuf, ARRAY_SIZE(wbuf),
				   rbuf, ARRAY_SIZE(rbuf),
				   AEON_DBG_PTP_TX_TS_TIMEOUT_US);
	if (ret)
		return ret;

	aeon_ipc_ptp_unpack_ns_sec(rbuf, ns, sec);

	return 0;
}

static int aeon_ipc_ptp_rx_ts_read(struct phy_device *phydev, u32 *ns, u64 *sec)
{
	u16 wbuf[1] = { 0 };
	u16 rbuf[5];
	int ret;

	ret = aeon_ipc_dbg_ptp_cmd(phydev, AEON_DBG_PTP_RX_TS_READ,
				   wbuf, ARRAY_SIZE(wbuf),
				   rbuf, ARRAY_SIZE(rbuf),
				   AEON_DBG_CMD_TIMEOUT_US_DEFAULT);
	if (ret)
		return ret;

	aeon_ipc_ptp_unpack_ns_sec(rbuf, ns, sec);

	return 0;
}

static int as22xxx_choose_phy(struct as22xxx_clock *clock,
			      struct phy_device *phydev)
{
	if (aeon_chosen_phy == -1 && !clock->chosen)
		return 1;

	if (aeon_chosen_phy == phydev->mdio.addr)
		return 1;

	return 0;
}

static struct as22xxx_clock *as22xxx_clock_get(struct as22xxx_clock *clock)
{
	if (clock)
		mutex_lock(&clock->clock_lock);
	return clock;
}

static void as22xxx_clock_put(struct as22xxx_clock *clock)
{
	mutex_unlock(&clock->clock_lock);
}

static int ptp_as22xxx_adjfine(struct ptp_clock_info *ptp, long scaled_ppm)
{
	struct as22xxx_clock *clock = container_of(ptp, struct as22xxx_clock, caps);
	struct phy_device *phydev = clock->chosen->phydev;
	u64 nominal, sym_nominal;
	u64 value, sym_value = 0;
	int ret;

	ret = as22xxx_ptp_timer_cfg_nominal(phydev->speed, &nominal, &sym_nominal);
	if (ret) {
		phydev_dbg(phydev, "adjfine: no timestamping timer at speed %d\n",
			   phydev->speed);
		return ret;
	}

	/* Every timer is scaled by the same ppm so they stay in step. */
	value = as22xxx_ptp_scale_period(nominal, scaled_ppm);
	if (sym_nominal)
		sym_value = as22xxx_ptp_scale_period(sym_nominal, scaled_ppm);

	phydev_err(phydev, "as22xxx adjfine: speed=%d scaled_ppm=%ld nominal=0x%llx value=0x%llx sym_nominal=0x%llx sym_value=0x%llx\n",
		   phydev->speed, scaled_ppm, nominal, value, sym_nominal, sym_value);

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret) {
		phydev_err(phydev, "adjfine IPC sync parity failed: %d\n", ret);
		return ret;
	}

	/* Incremental value for PTP timer counter in every PTP clock cycle.
	 * value always fits in 32 bits: the largest nominal it is scaled
	 * from is 0x80000000, and max_adj keeps it far below 2^32.
	 */
	ret = aeon_ipc_ptp_adjfine(phydev, (u32)value, sym_value);
	if (ret)
		phydev_err(phydev, "adjfine: IPC command failed: %d\n", ret);

	return ret;
}

static int ptp_as22xxx_adjtime(struct ptp_clock_info *ptp, s64 delta)
{
	struct as22xxx_clock *clock = container_of(ptp, struct as22xxx_clock, caps);
	struct phy_device *phydev = clock->chosen->phydev;
	int ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret) {
		phydev_err(phydev, "adjtime: IPC sync parity failed: %d\n", ret);
		return ret;
	}

	/* Firmware performs the whole match-load sequence (read GLB, arm
	 * GLB's match/load, then mirror the same load onto PMA) via
	 * ptp_tmr_read()/ptp_tmr_mch_load() -- see cfg_ptp_adjtime() -- in
	 * one IPC round trip, instead of the driver hand-rolling the
	 * match/load/ld_ctrl register sequence itself over MDIO.
	 */
	ret = aeon_ipc_ptp_adjtime(phydev, delta);
	if (ret)
		phydev_err(phydev, "adjtime: IPC command failed: %d\n", ret);

	phydev_dbg(phydev, "as22xxx adjtime: delta=%lld (via IPC, ret=%d)\n", delta, ret);

	return ret;
}

static int ptp_as22xxx_gettime(struct ptp_clock_info *ptp, struct timespec64 *ts)
{
	struct as22xxx_clock *clock = container_of(ptp, struct as22xxx_clock, caps);
	struct phy_device *phydev = clock->chosen->phydev;
	u64 sec;
	u32 ns;
	int ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret) {
		phydev_err(phydev, "gettime: IPC sync parity failed: %d\n", ret);
		return ret;
	}

	ret = aeon_ipc_ptp_gettime(phydev, &ns, &sec);
	if (ret) {
		phydev_err(phydev, "gettime: IPC command failed: %d\n", ret);
		return ret;
	}

	ts->tv_nsec = ns;
	ts->tv_sec = sec;

	phydev_dbg(phydev, "as22xxx gettime: sec=%llu ns=%u\n", sec, ns);

	return 0;
}

static int ptp_as22xxx_settime(struct ptp_clock_info *ptp,
			const struct timespec64 *ts)
{
	struct as22xxx_clock *clock = container_of(ptp, struct as22xxx_clock, caps);
	struct phy_device *phydev = clock->chosen->phydev;
	u64 rb_sec;
	u32 rb_ns;
	int ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret) {
		phydev_err(phydev, "settime: IPC sync parity failed: %d\n", ret);
		return ret;
	}

	/* Firmware writes the LOAD_* registers and immediately reads the
	 * live NS/SEC back for the same diagnostic purpose the original
	 * readback served (checking whether the write took effect
	 * immediately) -- see cfg_ptp_settime(). Only the LOAD registers are
	 * written; this does not arm a match-load.
	 */
	ret = aeon_ipc_ptp_settime(phydev, ts->tv_nsec, ts->tv_sec, &rb_ns, &rb_sec);
	if (ret) {
		phydev_err(phydev, "settime: IPC command failed: %d\n", ret);
		return ret;
	}

	phydev_dbg(phydev, "as22xxx settime: requested sec=%lld ns=%ld, live readback right after sec=%llu ns=%u\n",
		   ts->tv_sec, ts->tv_nsec, rb_sec, rb_ns);

	return 0;
}

static void as22xxx_clock_init(struct as22xxx_clock *clock, struct mii_bus *bus)
{
	INIT_LIST_HEAD(&clock->list);
	clock->bus = bus;
	mutex_init(&clock->clock_lock);

	clock->caps.owner = THIS_MODULE;
	snprintf(clock->caps.name, sizeof(clock->caps.name), "as22xxx timer");
	/* Maximum frequency adjustment, in parts per billion */
	clock->caps.max_adj = 100000;
	clock->caps.n_alarm = 0;
	clock->caps.n_ext_ts = 0;
	clock->caps.n_per_out = 0;
	clock->caps.n_pins = 0;
	clock->caps.pps = 0;
	clock->caps.adjfine = ptp_as22xxx_adjfine;
	clock->caps.adjtime = ptp_as22xxx_adjtime;
	clock->caps.gettime64 = ptp_as22xxx_gettime;
	clock->caps.settime64 = ptp_as22xxx_settime;

	/* Get a reference to this bus instance */
	get_device(&bus->dev);
}

static struct as22xxx_clock *as22xxx_clock_get_bus(struct mii_bus *bus)
{
	struct as22xxx_clock *clock = NULL, *tmp;
	struct list_head *this;

	mutex_lock(&aeon_ptp_clocks_lock);

	list_for_each(this, &aeon_ptp_clocks) {
		tmp = list_entry(this, struct as22xxx_clock, list);
		if (tmp->bus == bus) {
			clock = tmp;
			break;
		}
	}
	if (clock)
		goto out;

	clock = kzalloc(sizeof(*clock), GFP_KERNEL);
	if (!clock)
		goto out;

	as22xxx_clock_init(clock, bus);
	list_add_tail(&clock->list, &aeon_ptp_clocks);
out:
	mutex_unlock(&aeon_ptp_clocks_lock);

	return as22xxx_clock_get(clock);
}

static int as22xxx_ts_info(struct mii_timestamper *mii_ts,
			struct kernel_ethtool_ts_info *info)
{
	struct as2xxxx_priv *priv =
		container_of(mii_ts, struct as2xxxx_priv, mii_ts);

	info->so_timestamping =
		SOF_TIMESTAMPING_TX_HARDWARE |
		SOF_TIMESTAMPING_RX_HARDWARE |
		SOF_TIMESTAMPING_RAW_HARDWARE;

	info->phc_index = ptp_clock_index(priv->clock->ptp_clock);
	info->tx_types =
		(1 << HWTSTAMP_TX_OFF) |
		(1 << HWTSTAMP_TX_ON)  |
		(1 << HWTSTAMP_TX_ONESTEP_SYNC);
	info->rx_filters =
		(1 << HWTSTAMP_FILTER_ALL);

	return 0;
}

/* mii_timestamper.hwtstamp: the core has already copied the request in
 * from userspace and copies the (possibly downgraded) rx_filter back out
 * afterwards, so this only has to validate and apply cfg in place.
 */
static int as22xxx_hwtstamp(struct mii_timestamper *mii_ts,
			    struct kernel_hwtstamp_config *cfg,
			    struct netlink_ext_ack *extack)
{
	struct as2xxxx_priv *priv =
		container_of(mii_ts, struct as2xxxx_priv, mii_ts);

	if (cfg->tx_type < 0 || cfg->tx_type > HWTSTAMP_TX_ONESTEP_SYNC)
		return -ERANGE;

	priv->hwts_tx_en = cfg->tx_type;

	switch (cfg->rx_filter) {
	case HWTSTAMP_FILTER_NONE:
		priv->hwts_rx_en = 0;
		priv->layer = 0;
		priv->version = 0;
		break;
	case HWTSTAMP_FILTER_PTP_V1_L4_EVENT:
	case HWTSTAMP_FILTER_PTP_V1_L4_SYNC:
	case HWTSTAMP_FILTER_PTP_V1_L4_DELAY_REQ:
		priv->hwts_rx_en = 1;
		priv->layer = PTP_CLASS_L4;
		priv->version = PTP_CLASS_V1;
		cfg->rx_filter = HWTSTAMP_FILTER_PTP_V1_L4_EVENT;
		break;
	case HWTSTAMP_FILTER_PTP_V2_L4_EVENT:
	case HWTSTAMP_FILTER_PTP_V2_L4_SYNC:
	case HWTSTAMP_FILTER_PTP_V2_L4_DELAY_REQ:
		priv->hwts_rx_en = 1;
		priv->layer = PTP_CLASS_L4;
		priv->version = PTP_CLASS_V2;
		cfg->rx_filter = HWTSTAMP_FILTER_PTP_V2_L4_EVENT;
		break;
	case HWTSTAMP_FILTER_PTP_V2_L2_EVENT:
	case HWTSTAMP_FILTER_PTP_V2_L2_SYNC:
	case HWTSTAMP_FILTER_PTP_V2_L2_DELAY_REQ:
		priv->hwts_rx_en = 1;
		priv->layer = PTP_CLASS_L2;
		priv->version = PTP_CLASS_V2;
		cfg->rx_filter = HWTSTAMP_FILTER_PTP_V2_L2_EVENT;
		break;
	case HWTSTAMP_FILTER_PTP_V2_EVENT:
	case HWTSTAMP_FILTER_PTP_V2_SYNC:
	case HWTSTAMP_FILTER_PTP_V2_DELAY_REQ:
		priv->hwts_rx_en = 1;
		priv->layer = PTP_CLASS_L4 | PTP_CLASS_L2;
		priv->version = PTP_CLASS_V2;
		cfg->rx_filter = HWTSTAMP_FILTER_PTP_V2_EVENT;
		break;
	default:
		return -ERANGE;
	}

	return 0;
}

/* Returns the PTPv2 messageType for skb, or a negative value if it isn't
 * a parseable PTPv2 message (wrong version, or the header doesn't fully
 * fit in the skb yet). Shared by the one-step-sync check in
 * as22xxx_txtstamp() and the sync/delay_req RX filter in
 * as22xxx_rxtstamp().
 */
static int as22xxx_ptpv2_msgtype(struct sk_buff *skb, unsigned int type)
{
	struct ptp_header *hdr;

	if (!(type & PTP_CLASS_V2))
		return -1;

	hdr = ptp_parse_header(skb, type);
	if (!hdr)
		return -1;

	return ptp_get_msgtype(hdr, type);
}

static bool as22xxx_is_ptpv2_sync(struct sk_buff *skb, unsigned int type)
{
	return as22xxx_ptpv2_msgtype(skb, type) == PTP_MSGTYPE_SYNC;
}

/* RX capture filter: as22xxx_rxtstamp() only queues Sync and Delay_Req
 * for hardware timestamp capture. Everything else (Announce, Follow_Up,
 * Delay_Resp, Management, Signaling, non-v2 traffic, ...) is left for
 * the normal kernel RX path to handle untouched.
 */
static bool as22xxx_is_ptpv2_sync_or_delayreq(struct sk_buff *skb, unsigned int type)
{
	int msgtype = as22xxx_ptpv2_msgtype(skb, type);

	return msgtype == PTP_MSGTYPE_SYNC ||
	       msgtype == PTP_MSGTYPE_DELAY_REQ;
}

/* Actual PTP timestamp read for RX events, run from process context
 * (rx_ts_work) so the IPC command (aeon_ipc_ptp_rx_ts_read(), which sleeps
 * on priv->ipc_lock) is safe to do here -- rxtstamp() itself runs in
 * NAPI/softirq context, where that can't safely be taken.
 *
 * Drains the whole queue in arrival order, one FIFO read per skb, so the
 * n-th queued skb always gets the n-th hardware timestamp.
 */
static void as22xxx_rx_ts_work(struct work_struct *work)
{
	struct as2xxxx_priv *priv =
		container_of(work, struct as2xxxx_priv, rx_ts_work);
	struct phy_device *phydev = priv->phydev;
	struct skb_shared_hwtstamps *shhwtstamps;
	struct sk_buff *skb;
	u64 sec;
	u32 ns;
	int ret;

	while ((skb = skb_dequeue(&priv->rx_queue))) {
		sec = 0;
		ns = 0;

		ret = aeon_ipc_sync_parity(phydev, priv);
		if (ret) {
			phydev_err(phydev, "rx_ts_work: IPC sync parity failed: %d, delivering skb without hwtstamp\n",
				   ret);
			netif_rx(skb);
			continue;
		}

		/* aeon_ipc_dbg_ptp_cmd() (called by aeon_ipc_ptp_rx_ts_read())
		 * already serializes against other concurrent PTP IPC commands,
		 * including as22xxx_tx_ts_work() -- both do an enable..restore
		 * dance on the shared event capture control register in
		 * firmware, and running them concurrently would let one side's
		 * "restore" clobber the other side's still-in-progress capture.
		 */
		ret = aeon_ipc_ptp_rx_ts_read(phydev, &ns, &sec);
		if (ret) {
			phydev_err(phydev, "rx_ts_work: IPC command failed: %d, delivering skb without hwtstamp\n",
				   ret);
			netif_rx(skb);
			continue;
		}
		if (ns == 0) {
			phydev_err(phydev, "as22xxx rx_ts_work: type=0x%x RX timestamp ns stayed 0, delivering skb without hwtstamp\n",
				   AS22XXX_SKB_PTP_TYPE(skb));
			netif_rx(skb);
			continue;
		}

		shhwtstamps = skb_hwtstamps(skb);
		memset(shhwtstamps, 0, sizeof(*shhwtstamps));
		shhwtstamps->hwtstamp = ktime_set(sec, ns);
		netif_rx(skb);
	}
}

/* mii_timestamper.rxtstamp: called from the core PHY timestamping path
 * inside NAPI/softirq context. Can't do the IPC command here
 * (aeon_ipc_ptp_rx_ts_read() takes a sleeping mutex), so just hand the skb
 * off to rx_ts_work and return true to claim ownership --
 * as22xxx_rx_ts_work() delivers it with netif_rx() once the timestamp has
 * actually been read.
 *
 * Only Sync and Delay_Req are queued for hardware capture; everything
 * else is left alone (return false) so the normal kernel RX path
 * delivers it untouched.
 */
static bool as22xxx_rxtstamp(struct mii_timestamper *mii_ts,
				 struct sk_buff *skb, int type)
{
	struct as2xxxx_priv *priv =
		container_of(mii_ts, struct as2xxxx_priv, mii_ts);

	if (!as22xxx_is_ptpv2_sync_or_delayreq(skb, type))
		return false;

	/* Never drop here: the hardware has already put this packet's
	 * timestamp in its FIFO, so discarding the skb would leave that
	 * entry behind and shift every later RX timestamp by one packet.
	 */
	AS22XXX_SKB_PTP_TYPE(skb) = type;
	skb_queue_tail(&priv->rx_queue, skb);
	schedule_work(&priv->rx_ts_work);

	return true;
}

/* Actual PTP timestamp read for TX events, run from process context
 * (tx_ts_work) so the IPC command (aeon_ipc_ptp_tx_ts_read(), which sleeps
 * on priv->ipc_lock) is safe to do here -- txtstamp() itself runs with BH
 * disabled (qdisc/xmit path), where that isn't safe.
 *
 * Drains the whole queue in transmit order, one FIFO read per skb, so the
 * n-th queued skb always gets the n-th hardware timestamp.
 */
static void as22xxx_tx_ts_work(struct work_struct *work)
{
	struct as2xxxx_priv *priv =
		container_of(work, struct as2xxxx_priv, tx_ts_work);
	struct phy_device *phydev = priv->phydev;
	struct skb_shared_hwtstamps shhwtstamps;
	struct sk_buff *skb;
	u64 sec;
	u32 ns;
	int ret;

	while ((skb = skb_dequeue(&priv->tx_queue))) {
		sec = 0;
		ns = 0;

		ret = aeon_ipc_sync_parity(phydev, priv);
		if (ret) {
			phydev_err(phydev, "tx_ts_work: IPC sync parity failed: %d, dropping\n",
				   ret);
			kfree_skb(skb);
			continue;
		}

		ret = aeon_ipc_ptp_tx_ts_read(phydev, &ns, &sec);
		if (ret) {
			phydev_err(phydev, "tx_ts_work: IPC command failed: %d, dropping\n", ret);
			kfree_skb(skb);
			continue;
		}
		if (ns == 0) {
			phydev_warn(phydev, "TX timestamp ns stayed 0, dropping\n");
			kfree_skb(skb);
			continue;
		}

		memset(&shhwtstamps, 0, sizeof(shhwtstamps));
		shhwtstamps.hwtstamp = ktime_set(sec, ns);
		/* Consumes skb -- queues it to the socket's error queue (or
		 * frees it), unlike skb_tstamp_tx(). Do not free skb after
		 * this call.
		 */
		skb_complete_tx_timestamp(skb, &shhwtstamps);
	}
}

/* mii_timestamper.txtstamp: called from the core PHY timestamping path
 * in the qdisc/xmit path, which runs with BH disabled. Only hand the skb
 * off to tx_ts_work here; no IPC access happens inline.
 */
static void as22xxx_txtstamp(struct mii_timestamper *mii_ts,
				struct sk_buff *skb, int type)
{
	struct as2xxxx_priv *priv =
		container_of(mii_ts, struct as2xxxx_priv, mii_ts);

	/* In one-step mode Sync is stamped directly into its own
	 * correctionField by the PHY as it leaves; no software TX timestamp
	 * or Follow_Up is expected, so just release the skb. Delay_Req is
	 * never one-step and still goes through the capture path below.
	 */
	if (priv->hwts_tx_en == HWTSTAMP_TX_ONESTEP_SYNC &&
		as22xxx_is_ptpv2_sync(skb, type)) {
		kfree_skb(skb);
		return;
	}

	/* Never drop a queued skb here -- see rxtstamp(). */
	skb_queue_tail(&priv->tx_queue, skb);
	schedule_work(&priv->tx_ts_work);
}

static int as22xxx_probe(struct phy_device *phydev)
{
	struct as22xxx_clock *clock;
	struct as2xxxx_priv *priv;
	int ret;

	priv = devm_kzalloc(&phydev->mdio.dev,
			    sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	phydev->priv = priv;

	ret = devm_mutex_init(&phydev->mdio.dev,
			      &priv->ipc_lock);
	if (ret)
		return ret;

	/* Even if PHY declare support for Clause 22 register,
	 * Clause 45 register should be used for ANEG configuration
	 * and restart. Clear the C22 bit for devices_in_package to
	 * force C45 generic OPs in generic PHY ANGE OPs.
	 */
	phydev->c45_ids.devices_in_package &= ~BIT(0);

	ret = aeon_ipc_sync_parity(phydev, priv);
	if (ret)
		return ret;

	ret = aeon_ipc_get_fw_version(phydev);
	if (ret)
		return ret;

	ret = as22xxx_set_trd_swap(phydev);
	if (ret)
		return ret;

	ret = aeon_config_led(phydev);
	if (ret)
		return ret;

	ret = aeon_dpc_ra_enable(phydev);
	if (ret)
		return ret;

	ret = as2xxxx_restart_dpc_fsm(phydev);
	if (ret)
		return ret;

	ret = as2xxxx_debugfs_init(phydev);
	if (ret)
		return ret;
	pr_info("as22xxx debugfs init ok!\n");

	clock = as22xxx_clock_get_bus(phydev->mdio.bus);
	if (!clock)
		return -ENOMEM;

	priv->phydev = phydev;
	priv->clock = clock;

	if (as22xxx_choose_phy(clock, phydev)) {
		clock->chosen = priv;
		clock->ptp_clock = ptp_clock_register(&clock->caps,
						      &phydev->mdio.dev);
		if (IS_ERR(clock->ptp_clock)) {
			ret = PTR_ERR(clock->ptp_clock);
			clock->chosen = NULL;
			as22xxx_clock_put(clock);
			return ret;
		}
	}

	skb_queue_head_init(&priv->rx_queue);
	skb_queue_head_init(&priv->tx_queue);
	ret = devm_mutex_init(&phydev->mdio.dev, &priv->capture_lock);
	if (ret) {
		as22xxx_clock_put(clock);
		return ret;
	}
	INIT_WORK(&priv->tx_ts_work, as22xxx_tx_ts_work);
	INIT_WORK(&priv->rx_ts_work, as22xxx_rx_ts_work);

	/* Hand the timestamping ops to the PHY core. phydev->mii_ts has to
	 * be set before the netdev attaches to this PHY, which is why it
	 * happens here in probe() rather than config_init().
	 */
	priv->mii_ts.rxtstamp = as22xxx_rxtstamp;
	priv->mii_ts.txtstamp = as22xxx_txtstamp;
	priv->mii_ts.hwtstamp = as22xxx_hwtstamp;
	priv->mii_ts.ts_info = as22xxx_ts_info;
	phydev->mii_ts = &priv->mii_ts;
	phydev->default_timestamp = true;

	as22xxx_clock_put(clock);

	return 0;
}

static int as2xxxx_read_link(struct phy_device *phydev, int *bmcr)
{
	int status;
	bool link_up;

	/* Normal C22 BMCR report inconsistent data, use
	 * the mapped C22 in C45 to have more consistent link info.
	 */
	*bmcr = aeon_cl45_read(phydev, MDIO_MMD_AN,
			       AS2XXXX_MDIO_AN_C22 + MII_BMCR);
	if (*bmcr < 0)
		return *bmcr;

	/* Autoneg is being started, therefore disregard current
	 * link status and report link as down.
	 */
	if (*bmcr & BMCR_ANRESTART) {
		phydev->link = 0;
		return 0;
	}

	status = aeon_cl45_read(phydev, MDIO_MMD_AN, AN_STATES1_ADDR);
	if (status < 0)
		return status;

	link_up = ((status & AN_STATES1_ARB_MASK) >> AN_STATES1_ARB_OFST) == LINK_GOOD;
	phydev->link = link_up;
	phydev->autoneg_complete = link_up;

	/* Consider the case that autoneg was started and "aneg complete"
	 * bit has been reset, but "link up" bit not yet.
	 */
	if (phydev->autoneg == AUTONEG_ENABLE && !phydev->autoneg_complete)
		phydev->link = 0;

	return 0;
}

static int as2xxxx_read_c22_lpa(struct phy_device *phydev)
{
	int lpagb, lpa, lpa_10gbt;

	/* MII_STAT1000 are only filled in the mapped C22
	 * in C45, use that to fill lpagb values and check.
	 */
	lpagb = aeon_cl45_read(phydev, MDIO_MMD_AN,
			       AS2XXXX_MDIO_AN_C22 + MII_STAT1000);
	if (lpagb < 0)
		return lpagb;

	if (lpagb & LPA_1000MSFAIL) {
		int adv = aeon_cl45_read(phydev, MDIO_MMD_AN,
					 AS2XXXX_MDIO_AN_C22 + MII_CTRL1000);

		if (adv < 0)
			return adv;

		if (adv & CTL1000_ENABLE_MASTER)
			phydev_err(phydev, "Master/Slave resolution failed, maybe conflicting manual settings?\n");
		else
			phydev_err(phydev, "Master/Slave resolution failed\n");
		return -ENOLINK;
	}

	mii_stat1000_mod_linkmode_lpa_t(phydev->lp_advertising,
					lpagb);

	lpa = aeon_cl45_read(phydev, MDIO_MMD_AN,
			     AS2XXXX_MDIO_AN_C22 + MII_LPA);
	if (lpa < 0)
		return lpa;

	mii_lpa_mod_linkmode_lpa_t(phydev->lp_advertising, lpa);

	lpa_10gbt = aeon_cl45_read(phydev, MDIO_MMD_AN, MDIO_AN_10GBT_STAT);
	if (lpa_10gbt < 0)
		return lpa_10gbt;

	mii_10gbt_stat_mod_linkmode_lpa_t(phydev->lp_advertising, lpa_10gbt);

	return 0;
}

static void aeon_resolve_aneg_linkmode(struct phy_device *phydev)
{
	__ETHTOOL_DECLARE_LINK_MODE_MASK(common);

	linkmode_and(common, phydev->lp_advertising, phydev->advertising);
	phy_resolve_aneg_pause(phydev);
}

static int aeon_read_status(struct phy_device *phydev)
{
	int bmcr, old_link = phydev->link;
	int speed;
	int ret;

	ret = as2xxxx_read_link(phydev, &bmcr);
	if (ret)
		return ret;

	/* why bother the PHY if nothing can have changed */
	if (phydev->autoneg == AUTONEG_ENABLE && old_link && phydev->link)
		return 0;

	phydev->speed = SPEED_UNKNOWN;
	phydev->duplex = DUPLEX_UNKNOWN;
	phydev->pause = 0;
	phydev->asym_pause = 0;

	if (phydev->autoneg == AUTONEG_ENABLE) {
		if (!phydev->autoneg_complete) {
			mii_stat1000_mod_linkmode_lpa_t(phydev->lp_advertising,
							0);
			mii_lpa_mod_linkmode_lpa_t(phydev->lp_advertising, 0);
			return 0;
		}

		ret = as2xxxx_read_c22_lpa(phydev);
		if (ret)
			return ret;

		aeon_resolve_aneg_linkmode(phydev);
	} else {
		linkmode_zero(phydev->lp_advertising);
	}

	speed = aeon_cl45_read(phydev, MDIO_MMD_VEND1,
			       VEND1_SPEED_STATUS);
	if (speed < 0)
		return speed;

	switch (speed & VEND1_SPEED_MASK) {
	case VEND1_SPEED_10000:
		phydev->speed = SPEED_10000;
		phydev->duplex = DUPLEX_FULL;
		break;
	case VEND1_SPEED_5000:
		phydev->speed = SPEED_5000;
		phydev->duplex = DUPLEX_FULL;
		break;
	case VEND1_SPEED_2500:
		phydev->speed = SPEED_2500;
		phydev->duplex = DUPLEX_FULL;
		break;
	case VEND1_SPEED_1000:
		phydev->speed = SPEED_1000;
		if (bmcr & BMCR_FULLDPLX)
			phydev->duplex = DUPLEX_FULL;
		else
			phydev->duplex = DUPLEX_HALF;
		break;
	case VEND1_SPEED_100:
		phydev->speed = SPEED_100;
		phydev->duplex = DUPLEX_FULL;
		break;
	case VEND1_SPEED_10:
		phydev->speed = SPEED_10;
		phydev->duplex = DUPLEX_FULL;
		break;
	}

	pr_info("AS2xxxx: Copper link status: link=%d, speed=%d, duplex=%d, autoneg=%d\n",
	phydev->link, phydev->speed, phydev->duplex, phydev->autoneg);

	return 0;
}

/*
 * PHY LED drivers typically do not support software brightness control.
 * Only hardware triggers (netdev/link/activity) are supported.
 * Implement brightness_set as a no-op to avoid overwriting hardware trigger configuration.
 */
static int aeon_led_brightness_set(struct phy_device *phydev,
				   u8 index, enum led_brightness value)
{
	/* Nothing to do, hardware controls LED state */
	return 0;
}

static int aeon_led_hw_is_supported(struct phy_device *phydev, u8 index,
				    unsigned long rules)
{
	int i;

	if (index >= AEON_MAX_LEDS)
		return -EINVAL;

	for (i = 0; i < ARRAY_SIZE(as2xxxx_led_supported_pattern); i++)
		if (rules == as2xxxx_led_supported_pattern[i].pattern)
			return 0;

	return -EOPNOTSUPP;
}

static int aeon_led_hw_control_get(struct phy_device *phydev, u8 index,
				   unsigned long *rules)
{
	int i, val = -1;

	if (index > AEON_MAX_LEDS)
		return -EINVAL;

	if (index == AEON_LED0) {
		for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++)
			if (custome_cfg[0] == as2xxxx_led_map[i].mode)
				val = as2xxxx_led_map[i].map;
	} else if (index == AEON_LED1) {
		for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++)
			if (custome_cfg[1] == as2xxxx_led_map[i].mode)
				val = as2xxxx_led_map[i].map;
	} else if (index == AEON_LED2) {
		for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++)
			if (custome_cfg[2] == as2xxxx_led_map[i].mode)
				val = as2xxxx_led_map[i].map;
	} else if (index == AEON_LED3) {
		for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++)
			if (custome_cfg[3] == as2xxxx_led_map[i].mode)
				val = as2xxxx_led_map[i].map;
	} else if (index == AEON_LED4) {
		for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++)
			if (custome_cfg[4] == as2xxxx_led_map[i].mode)
				val = as2xxxx_led_map[i].map;
	} else {
		phydev_dbg(phydev, "AEON support five leds, check index\r\n");
	}

	for (i = 0; i < ARRAY_SIZE(as2xxxx_led_supported_pattern); i++)
		if (val == as2xxxx_led_supported_pattern[i].val) {
			*rules = as2xxxx_led_supported_pattern[i].pattern;
			return 0;
		}

	/* Should be impossible */
	return -EINVAL;
}

static int aeon_led_hw_control_set(struct phy_device *phydev, u8 index,
				   unsigned long rules)
{
	int i;
	u16 vend_event = 0;
	bool event_found = false;
	u16 hw_mode = 0;
	bool mode_found = false;

	if (index >= AEON_MAX_LEDS)
		return -EINVAL;

	/* 1. find VEND1 event from rules */
	for (i = 0; i < ARRAY_SIZE(as2xxxx_led_supported_pattern); i++) {
		if (as2xxxx_led_supported_pattern[i].pattern == rules) {
			vend_event = as2xxxx_led_supported_pattern[i].val;
			event_found = true;
			break;
		}
	}

	if (!event_found)
		return -EINVAL;

	/* 2. find hw mode form VEND1 event */
	for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++) {
		if (as2xxxx_led_map[i].map == vend_event) {
			hw_mode = as2xxxx_led_map[i].mode;
			mode_found = true;
			break;
		}
	}

	if (!mode_found)
		return -EINVAL;

	/* 3. save hw mode */
	switch (index) {
	case AEON_LED0:
		custome_cfg[0] = hw_mode;
		break;
	case AEON_LED1:
		custome_cfg[1] = hw_mode;
		break;
	case AEON_LED2:
		custome_cfg[2] = hw_mode;
		break;
	case AEON_LED3:
		custome_cfg[3] = hw_mode;
		break;
	case AEON_LED4:
		custome_cfg[4] = hw_mode;
		break;
	default:
		return -EINVAL;
	}

	aeon_ipc_set_led_cfg(custome_cfg[0], custome_cfg[1], custome_cfg[2],
			     custome_cfg[3], custome_cfg[4],
			     custome_cfg[5], custome_cfg[6], phydev);

	return 0;
}

static int aeon_led_polarity_set(struct phy_device *phydev, int index,
				 unsigned long modes)
{
	bool led_active_low = false;
	u32 mode;

	if (index >= AEON_MAX_LEDS)
		return -EINVAL;

	for_each_set_bit(mode, &modes, __PHY_LED_MODES_NUM) {
		switch (mode) {
		case PHY_LED_ACTIVE_LOW:
			led_active_low = true;
			break;
		case PHY_LED_ACTIVE_HIGH: /* default mode */
			led_active_low = false;
			break;
		default:
			return -EINVAL;
		}
	}

	if (led_active_low)
		custome_cfg[5] |= BIT(index);
	else
		custome_cfg[5] &= ~BIT(index);

	return aeon_ipc_set_led_cfg(custome_cfg[0], custome_cfg[1], custome_cfg[2],
				    custome_cfg[3], custome_cfg[4],
				    custome_cfg[5], custome_cfg[6], phydev);
}

static void aeon_cl45_write_burst(struct phy_device *phydev, unsigned int dev_addr,
				  unsigned int phy_reg, const unsigned char *data,
				  int size)
{
	unsigned short write_data = 0, i = 0;

	for (i = 0; i < size; i += 2) {
		write_data = (data[i + 1] << 8) | data[i];
		phy_write_mmd(phydev, dev_addr, phy_reg, write_data);
	}
}

static int aeon_set_default_value(struct phy_device *phydev)
{
	static const unsigned char base_data[] = {0x32, 0x30, 0x32, 0x33, 0x30, 0x37, 0x31, 0x34};
	unsigned char bytebuf[16];
	unsigned short *wdata;
	unsigned int mask;
	int byte_count, wdata_count = 0;
	int pos = 0, val, ret = 0, remaining;
	unsigned char padded_bytes[MEM_WORD_SIZE] = {0};

	mask = param1 | 14;
	memcpy(bytebuf, base_data, sizeof(base_data));
	bytebuf[8] = mask & 0xff;
	bytebuf[9] = (mask >> 8) & 0xff;
	byte_count = 10;

	wdata = kmalloc_array(MAX_WDATA_SIZE, sizeof(unsigned short), GFP_KERNEL);
	if (!wdata)
		return -ENOMEM;

	while (pos + MEM_WORD_SIZE <= byte_count) {
		if (wdata_count + 2 > MAX_WDATA_SIZE) {
			pr_err("wdata array overflow\n");
			ret = -ENOSPC;
			goto cleanup;
		}

		wdata[wdata_count++] = get_unaligned_le16(&bytebuf[pos]);
		wdata[wdata_count++] = get_unaligned_le16(&bytebuf[pos + 2]);

		pos += MEM_WORD_SIZE;
	}

	remaining = byte_count - pos;
	if (remaining > 0) {
		if (wdata_count + 2 <= MAX_WDATA_SIZE) {
			/* Here we just need padded_bytes once, otherwise we need to read from mem */
			memcpy(padded_bytes, &bytebuf[pos], remaining);

			wdata[wdata_count++] = get_unaligned_le16(&padded_bytes[0]);
			wdata[wdata_count++] = get_unaligned_le16(&padded_bytes[2]);
		}
	}

	val = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL);
	val |= 0x12;
	phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL, val);

	phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_FW_START_ADDR, (u16)(AEON_MEM_DEFAULT_ADDR & 0xFFFF));

	aeon_phy_modify_mmd(phydev, MDIO_MMD_VEND1,
			    VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD,
			    0x3ffc, 0xc000);

	aeon_cl45_write_burst(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_MDIO_INDIRECT_LOAD, (unsigned char *)wdata, wdata_count * 2);

	val = aeon_cl45_read(phydev, MDIO_MMD_VEND1,
			     VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD);
	val &= 0x3FFF;
	phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_MDIO_INDIRECT_ADDRCMD, val);

	val = aeon_cl45_read(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL);
	val &= 0xFFED;
	phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_GLB_REG_CPU_CTRL, val);

cleanup:
	kfree(wdata);
	return ret;
}

static void as21xxx_set_fast_mdc_timing(struct phy_device *phydev)
{
	phy_write_mmd(phydev, MDIO_MMD_VEND1, 0x53, 0xFFFF);
	phy_write_mmd(phydev, MDIO_MMD_VEND1, 0x54, 0xFFFF);
	phy_write_mmd(phydev, MDIO_MMD_VEND1, 0x55, 0xFFFF);
}

static int as21xxx_match_phy_device(struct phy_device *phydev,
				    const struct phy_driver *phydrv)
{
	struct as2xxxx_priv *priv;
	u16 ret_sts;
	u32 phy_id;
	int ret;
	int cnt = 0;
	bool match_ok = false;

	phydev->c45_ids.mmds_present |= MDIO_DEVS_PMAPMD | MDIO_DEVS_PCS | MDIO_DEVS_AN;

	/* Read PHY ID to handle firmware loaded or HW reset */
	ret = phy_read_mmd(phydev, MDIO_MMD_PCS, MII_PHYSID1);
	/* as21xxx patch start */
	as21xxx_mdio_patch(phydev);
	/* as21xxx patch end */
	if (ret < 0)
		return ret;
	phy_id = ret << 16;

	ret = phy_read_mmd(phydev, MDIO_MMD_PCS, MII_PHYSID2);
	/* as21xxx patch start */
	as21xxx_mdio_patch(phydev);
	/* as21xxx patch end */
	if (ret < 0)
		return ret;
	phy_id |= ret;

	pr_info("As21xxx %s Detected ID %x for %x\n", AS2XXXX_DRV_VERSION, phy_id, phydev->mdio.addr);

	/* With PHY ID not the generic AS21xxx one assume
	 * the firmware just loaded
	 */
	if (phy_id != PHY_ID_AS21XXX_AN8831)
		return genphy_match_phy_device(phydev, (struct phy_driver *)phydrv);

	phydev->phy_id = phy_id;

	pr_info("Force enabling PTP clock for %x\n", phydev->mdio.addr);
	phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_PTP_CLK, 0x48);

	pr_info("Loading Firmware\n");

	/* Allocate temp priv and load the firmware */
	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	mutex_init(&priv->ipc_lock);

	ret = aeon_set_default_value(phydev);
	if (ret < 0)
		goto out;

	pr_info("set fast_mdc\n");
	as21xxx_set_fast_mdc_timing(phydev);

	/* Enable PTP clk if not already Enabled */
	ret = phy_set_bits_mmd(phydev, MDIO_MMD_VEND1, VEND1_PTP_CLK,
				   VEND1_PTP_CLK_EN);
	if (ret)
		goto out;

	do {
		ret = aeon_firmware_load(phydev);
		/* Sync parity */
		if (ret == 0) {
			ret = aeon_ipc_sync_parity(phydev, priv);
			if (ret == 0) {
				pr_info("AS21xxx(AN8831) Load Firmware Succ\n");
				break;
			}
		}
		cnt++;
		phy_device_reset(phydev, 1);
		usleep_range(5000, 6000);
		phy_device_reset(phydev, 0);
		usleep_range(5000, 6000);
		pr_info("AS21xxx(AN8831) Load Firmware Again!!\n");
	} while (cnt < FW_LOAD_TRY_NUM);

	if (ret) {
		phydev_err(phydev, "AS21xxx(AN8831) Load Firmware Failed!!!\n");
		goto out;
	}

	/* send a third NOOP cmd to wait for firmware finish loading */
	ret = aeon_ipc_noop(phydev, priv, &ret_sts);
	if (ret) {
		ret = aeon_firmware_load(phydev);
		if (ret)
			goto out;
	}
	mdelay(100);
	as21xxx_set_fast_mdc_timing(phydev);
	mdelay(100);

out:
	mutex_destroy(&priv->ipc_lock);
	kfree(priv);

	/* Return can either be 0 or a negative error code.
	 * Returning 0 here means THIS is NOT a suitable PHY.
	 *
	 * For the specific case of the generic Aeonsemi PHY ID that
	 * needs the firmware the be loaded first to have a correct PHY ID,
	 * this is OK as a matching PHY ID will be found right after.
	 * This relies on the driver probe order where the first PHY driver
	 * probed is the generic one.
	 */
	pr_info("Returning %d for device %x\n", ret, phydev->mdio.addr);
	if (!ret)
		match_ok = true;
	return match_ok ? 1 : 0;
}

static int as22xxx_match_phy_device(struct phy_device *phydev,
				    const struct phy_driver *phydrv)
{
	struct as2xxxx_priv *priv;
	u16 ret_sts;
	u32 phy_id;
	int ret;
	int cnt = 0;
	bool match_ok = false;

	phydev->c45_ids.mmds_present |= MDIO_DEVS_PMAPMD | MDIO_DEVS_PCS | MDIO_DEVS_AN;

	/* Read PHY ID to handle firmware loaded or HW reset */
	ret = aeon_cl45_read(phydev, MDIO_MMD_PCS, MII_PHYSID1);
	if (ret < 0)
		return ret;
	phy_id = ret << 16;

	ret = aeon_cl45_read(phydev, MDIO_MMD_PCS, MII_PHYSID2);
	if (ret < 0)
		return ret;
	phy_id |= ret;

	pr_info("As22xxx %s Detected ID %x for %x\n", AS2XXXX_DRV_VERSION, phy_id, phydev->mdio.addr);

	/* With PHY ID not the generic AS22xxx one assume
	 * the firmware just loaded
	 */
	if (phy_id != PHY_ID_AS22XXX_AN8833)
		return genphy_match_phy_device(phydev, (struct phy_driver *)phydrv);

	phydev->phy_id = phy_id;

	pr_info("Loading Firmware\n");

	/* Allocate temp priv and load the firmware */
	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	mutex_init(&priv->ipc_lock);

	ret = aeon_set_default_value(phydev);
	if (ret < 0)
		goto out;

	do {
		ret = aeon_firmware_load(phydev);
		/* Sync parity */
		if (ret == 0) {
			ret = aeon_ipc_sync_parity(phydev, priv);
			if (ret == 0) {
				pr_info("AS22xxx(AN8833) Load Firmware Succ\n");
				break;
			}
		}
		cnt++;
		phy_device_reset(phydev, 1);
		usleep_range(5000, 6000);
		phy_device_reset(phydev, 0);
		usleep_range(5000, 6000);
		pr_info("AS22xxx(AN8833) Load Firmware Again!!\n");
	} while (cnt < FW_LOAD_TRY_NUM);

	if (ret) {
		phydev_err(phydev, "AS22xxx(AN8833) Load Firmware Failed!!!\n");
		goto out;
	}

	/* send a third NOOP cmd to wait for firmware finish loading */
	ret = aeon_ipc_noop(phydev, priv, &ret_sts);
	if (ret) {
		ret = aeon_firmware_load(phydev);
		if (ret)
			goto out;
	}

out:
	mutex_destroy(&priv->ipc_lock);
	kfree(priv);

	/* Return can either be 0 or a negative error code.
	 * Returning 0 here means THIS is NOT a suitable PHY.
	 *
	 * For the specific case of the generic Aeonsemi PHY ID that
	 * needs the firmware the be loaded first to have a correct PHY ID,
	 * this is OK as a matching PHY ID will be found right after.
	 * This relies on the driver probe order where the first PHY driver
	 * probed is the generic one.
	 */
	pr_info("Returning %d for device %x\n", ret, phydev->mdio.addr);
	if (!ret)
		match_ok = true;
	return match_ok ? 1 : 0;
}

static int as2xxxx_c45_an_disable_aneg(struct phy_device *phydev)
{
	return aeon_phy_clear_bits_mmd(phydev, MDIO_MMD_AN, MDIO_CTRL1,
				       MDIO_AN_CTRL1_ENABLE | MDIO_AN_CTRL1_RESTART);
}

static int as2xxxx_c45_pma_setup_forced(struct phy_device *phydev)
{
	int ctrl1, ctrl2, ret;

	/* Half duplex is not supported */
	if (phydev->duplex != DUPLEX_FULL)
		return -EINVAL;

	ctrl1 = aeon_cl45_read(phydev, MDIO_MMD_PMAPMD, MDIO_CTRL1);
	if (ctrl1 < 0)
		return ctrl1;

	ctrl2 = aeon_cl45_read(phydev, MDIO_MMD_PMAPMD, MDIO_CTRL2);
	if (ctrl2 < 0)
		return ctrl2;

	ctrl1 &= ~MDIO_CTRL1_SPEEDSEL;
	/*
	 * PMA/PMD type selection is 1.7.5:0 not 1.7.3:0.  See 45.2.1.6.1
	 * in 802.3-2012 and 802.3-2015.
	 */
	ctrl2 &= ~(MDIO_PMA_CTRL2_TYPE | 0x30);

	switch (phydev->speed) {
	case SPEED_10:
		ctrl2 |= MDIO_PMA_CTRL2_10BT;
		break;
	case SPEED_100:
		ctrl1 |= MDIO_PMA_CTRL1_SPEED100;
		ctrl2 |= MDIO_PMA_CTRL2_100BTX;
		break;
	case SPEED_1000:
		ctrl1 |= MDIO_PMA_CTRL1_SPEED1000;
		/* Assume 1000base-T */
		ctrl2 |= MDIO_PMA_CTRL2_1000BT;
		break;
	case SPEED_2500:
		ctrl1 |= MDIO_CTRL1_SPEED2_5G;
		/* Assume 2.5Gbase-T */
		ctrl2 |= MDIO_PMA_CTRL2_2_5GBT;
		break;
	case SPEED_5000:
		ctrl1 |= MDIO_CTRL1_SPEED5G;
		/* Assume 5Gbase-T */
		ctrl2 |= MDIO_PMA_CTRL2_5GBT;
		break;
	case SPEED_10000:
		ctrl1 |= MDIO_CTRL1_SPEED10G;
		/* Assume 10Gbase-T */
		ctrl2 |= MDIO_PMA_CTRL2_10GBT;
		break;
	}

	ret = phy_write_mmd(phydev, MDIO_MMD_PMAPMD, MDIO_CTRL1, ctrl1);
	if (ret < 0)
		return ret;

	ret = phy_write_mmd(phydev, MDIO_MMD_PMAPMD, MDIO_CTRL2, ctrl2);
	if (ret < 0)
		return ret;

	return as2xxxx_c45_an_disable_aneg(phydev);
}

static int as2xxxx_c45_restart_aneg(struct phy_device *phydev)
{
	return aeon_phy_set_bits_mmd(phydev, MDIO_MMD_AN, MDIO_CTRL1,
				     MDIO_AN_CTRL1_ENABLE | MDIO_AN_CTRL1_RESTART);
}

static unsigned int get_par(struct phy_device *phydev)
{
	struct as2xxxx_priv *priv = phydev->priv;

	return priv->ipc_cmd_num & 0x1;
}

static void aeon_ipc_build_cmd(struct phy_device *phydev, unsigned short *cmd, short opcode, short size)
{
	struct as2xxxx_priv *priv = phydev->priv;
/*
 * """Construct the full command word.
 * 16-bit register is laid out as follows:
 * [1 cmd par][4 reserved][5 size][6 opcode]
 */

	unsigned short opcode_mask = (1 << IPC_NB_OPCODE) - 1;
	unsigned short size_mask = (1 << IPC_PAYLOAD_NB) - 1;
	unsigned short opcode_bits = opcode & opcode_mask;
	unsigned short size_bits = size & size_mask;
	unsigned short _cmd = 0;

	_cmd = (size_bits << IPC_NB_OPCODE) + opcode_bits;

	if (get_par(phydev) == 0)
		_cmd &= ~IPC_CMD_PARITY;
	else
		_cmd |= IPC_CMD_PARITY;

	*cmd = _cmd;
	priv->ipc_cmd_num++;
}

static void aeon_mdio_write_reg(struct phy_device *phydev, unsigned int reg_addr, unsigned short value)
{
	unsigned short dev_addr = (reg_addr >> 17) & 0x1F;
	unsigned short phy_reg = (reg_addr >> 1) & 0xFFFF;

	phy_write_mmd(phydev, dev_addr, phy_reg, value);
}

static void aeon_set_ipc_data_reg(struct phy_device *phydev, unsigned int len, unsigned short *val)
{
	int ii;

	if (len >= 8)
		len = 8;

	for (ii = 0; ii < len; ii++)
		aeon_mdio_write_reg(phydev, IPC_DATA0_BASEADDR + 2 * ii, *(val + ii));
}

static void aeon_send_ipc_cmd(struct phy_device *phydev, unsigned short cmd)
{
	aeon_mdio_write_reg(phydev, IPC_CMD_BASEADDR, cmd);
}
static int aeon_mdio_read_reg(struct phy_device *phydev, unsigned int reg_addr)
{
	int val = 0;
	unsigned short dev_addr = (reg_addr >> 17) & 0x1F;
	unsigned short phy_reg = (reg_addr >> 1) & 0xFFFF;

	val = aeon_cl45_read(phydev, dev_addr, phy_reg);
	return val;
}

static int aeon_get_ipc_status(struct phy_device *phydev)
{
	int val;

	val = aeon_mdio_read_reg(phydev, IPC_STS_BASEADDR);

	return val;
}

static void aeon_ipc_parse_sts(unsigned short sts, unsigned short *status,
			       unsigned short *opcode, unsigned short *size,
			       unsigned short *parity)
{
	/*
	 * """Parse the 16-bit full status into components.
	 * 16-bit status register is laid out as follows:
	 * [1 parity][5 size][6 opcode][4 status]
	 */
	unsigned short status_mask = (1 << IPC_NB_STATUS) - 1;
	unsigned short opcode_mask = (1 << IPC_NB_OPCODE) - 1;
	unsigned short size_mask = (1 << IPC_PAYLOAD_NB) - 1;

	/* Clip off status bits */
	*status = sts & status_mask;
	sts = (sts >> IPC_NB_STATUS);

	/* Clip off opcode */
	*opcode = (sts & opcode_mask);
	sts = (sts >> IPC_NB_OPCODE);

	/* Clip off size */
	*size = (sts & size_mask);
	sts = (sts >> IPC_PAYLOAD_NB);

	/* Get parity bit */
	*parity = sts & 1;
}

static unsigned short aeon_ipc_wait_cmd_done(struct phy_device *phydev, unsigned long *ns, unsigned short *ret_size)
{
	/*
	 * """Wait until IPC status handshake returns DONE or READY.
	 * timeout : seconds
	 * Returns
	 * -------
	 *  status : int
	 *  Return status:
	 *  opcode : int
	 *  serviced.
	 *  ret_size : int
	 *  Number of bytes in the return.
	 */
	struct timespec64 t1, t2;
	unsigned long _to, _ns = 0;
	unsigned short opcode, ret_par;
	unsigned short status = 0, par = 0;
	int sts;

	if (ns)
		_to = *ns;
	else
		_to = IPC_TIMEOUT;

	ktime_get_real_ts64(&t1);
	while ((par == 0) || ((status != IPC_STS_CMD_SUCCESS)
						&& (status != IPC_STS_CMD_ERROR))) {

		mdelay(10);
		sts = aeon_get_ipc_status(phydev);
		/* detect mdio read error */
		if (sts < 0) {
			phydev_err(phydev, "aeon_get_ipc_status mdio read failed %d\n", sts);
			status = IPC_STS_CMD_ERROR;
			break;
		}
		aeon_ipc_parse_sts(sts, &status, &opcode, ret_size, &ret_par);
		par = (get_par(phydev) != ret_par);

		/* Check return status */
		if (status == IPC_STS_CMD_ERROR)
			break;

		/* Check timeout */
		ktime_get_real_ts64(&t2);
		_ns = (t2.tv_sec - t1.tv_sec) * 1000000000 + t2.tv_nsec - t1.tv_nsec;
		if (_ns > _to)
			break;
	}

	return status;
}

static void aeon_ipc_cfg_param_direct(unsigned int data_len, unsigned short *data,
				      struct phy_device *phydev)
{
	struct as2xxxx_priv *priv = phydev->priv;
	unsigned short cmd, status, ret_size;
	struct device *dev = phydev_dev(phydev);
	unsigned short buf[8] = {0};

	if (!priv)
		return;

	mutex_lock(&priv->ipc_lock);

	buf[0] = IPC_CMD_CFG_DIRECT;
	if (data_len >= 7)
		data_len = 7;
	memcpy(&buf[1], data, data_len * 2);
	aeon_set_ipc_data_reg(phydev, data_len + 1, buf);
	aeon_ipc_build_cmd(phydev, &cmd, IPC_CMD_CFG_PARAM, 2 * (data_len + 1));
	aeon_send_ipc_cmd(phydev, cmd);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	mutex_unlock(&priv->ipc_lock);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "IPC cfg param direct return status: %x\n",
			status);
		return;
	}
}

static void aeon_receive_ipc_data(struct phy_device *phydev, unsigned short len,
				  unsigned short *data)
{
	int ii;
	int reg_val;

	if (len > 8)
		len = 8;
	for (ii = 0; ii < len; ii++) {
		reg_val = aeon_mdio_read_reg(phydev, IPC_DATA0_BASEADDR + (ii << 1));
		if (reg_val < 0) {
			phydev_err(phydev, "ipc data read fail idx=%d ret=%d\n", ii, reg_val);
			return;
		}
		data[ii] = (unsigned short)reg_val;
	}
}

static void aeon_cu_an_get_ms_cfg(unsigned short *ms_related_cfg,
				  struct phy_device *phydev)
{
	unsigned short data[2] = {0}, reg_num = 2;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_GET_MS_CFG;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
	aeon_receive_ipc_data(phydev, 3, (unsigned short *)ms_related_cfg);
}

static void aeon_cu_an_set_top_spd(unsigned short top_spd, struct phy_device *phydev)
{
	unsigned short data[3] = {0}, reg_num = 3;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_TOP_SPD;
	data[2] = top_spd;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

static void aeon_cu_an_restart(struct phy_device *phydev)
{
	unsigned short data[2] = {0}, reg_num = 2;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_RESTART;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

static void aeon_ipc_sync_parity_private(struct phy_device *phydev)
{
	unsigned long noop_to = 20;
	struct timespec64 t1, t2;
	unsigned long _to = IPC_TIMEOUT, _ns = 0;
	unsigned short cmd, par = 0;
	unsigned short sts, status, opcode, size, ret_par;
	struct device *dev = phydev_dev(phydev);

	/* Send first noop, no need to wait reply */
	aeon_ipc_build_cmd(phydev, &cmd, IPC_CMD_NOOP, 0);
	aeon_send_ipc_cmd(phydev, cmd);
	mdelay(noop_to);

	/* Send second noop, expect the correct parity to return */
	aeon_ipc_build_cmd(phydev, &cmd, IPC_CMD_NOOP, 0);
	aeon_send_ipc_cmd(phydev, cmd);
	par = 0;
	ktime_get_real_ts64(&t1);
	while (par == 0) {
		mdelay(10);
		sts = aeon_get_ipc_status(phydev);
		aeon_ipc_parse_sts(sts, &status, &opcode, &size, &ret_par);
		par = (get_par(phydev) != ret_par);

		/* Check timeout */
		ktime_get_real_ts64(&t2);
		_ns = (t2.tv_sec - t1.tv_sec) * 1000000000 + t2.tv_nsec - t1.tv_nsec;
		if (_ns > _to)
			break;
	}

	if (par == 0)
		dev_err(dev, "IPC sync failure: NOOP 3, sts: %x\n", aeon_get_ipc_status(phydev));
}

static void as2xxxx_apply_priv_data_config(struct phy_device *phydev)
{
	unsigned short ms_related_cfg[4] = {0};
	struct as2xxxx_priv *priv = phydev->priv;

	/* Get current master/slave config (if needed for your hardware) */
	if (!phydev) {
		pr_err("%s: an883x_dev is NULL!\n", __func__);
		return;
	}
	if (!priv)
		return;

	aeon_cu_an_get_ms_cfg(ms_related_cfg, phydev);
	/* Only set top speed if configured */
	if (priv->mdi_cfg.top_spd != 0xF)
		aeon_cu_an_set_top_spd(priv->mdi_cfg.top_spd, phydev);

	/* Sync parity (if required by your hardware) */
	aeon_ipc_sync_parity_private(phydev);
	/* Restart autonegotiation */
	aeon_cu_an_restart(phydev);
	pr_info("AN-related CFG finish, restart AN successfully!\n");
}

static int as2xxxx_c45_check_and_restart_aneg(struct phy_device *phydev, bool restart)
{
	int ret = 0;

	if (!restart) {
		/* Configure and restart aneg if it wasn't set before */
		ret = aeon_cl45_read(phydev, MDIO_MMD_AN, MDIO_CTRL1);
		if (ret < 0)
			return ret;

		if (!(ret & MDIO_AN_CTRL1_ENABLE))
			restart = true;
	}

	if (restart) {
		as2xxxx_apply_priv_data_config(phydev);
		ret = as2xxxx_c45_restart_aneg(phydev);
	}

	return ret;
}

static int get_speed_from_ethtool(struct phy_device *phydev)
{
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return -EINVAL;

	if (linkmode_test_bit(ETHTOOL_LINK_MODE_10000baseT_Full_BIT, phydev->advertising)) {
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T10G;
		pr_info("Detected 10Gbps advertising\n");
	} else if (linkmode_test_bit(ETHTOOL_LINK_MODE_5000baseT_Full_BIT, phydev->advertising)) {
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T5G;
		pr_info("Detected 5Gbps advertising\n");
	} else if (linkmode_test_bit(ETHTOOL_LINK_MODE_2500baseT_Full_BIT, phydev->advertising)) {
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T2P5G;
		pr_info("Detected 2.5Gbps advertising\n");
	} else if (linkmode_test_bit(ETHTOOL_LINK_MODE_1000baseT_Full_BIT, phydev->advertising)) {
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T1G;
		pr_info("Detected 1Gbps advertising\n");
	} else if (linkmode_test_bit(ETHTOOL_LINK_MODE_100baseT_Full_BIT, phydev->advertising)) {
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T100;
		pr_info("Detected 100Mbps advertising\n");
	} else if (linkmode_test_bit(ETHTOOL_LINK_MODE_10baseT_Full_BIT, phydev->advertising)) {
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T10;
		pr_info("Detected 10Mbps advertising\n");
	} else {
		pr_info("Unknown speed advertised, defaulting to 100Mbps\n");
		priv->mdi_cfg.top_spd = MDI_CFG_SPD_T100;
	}
	return 1;
}

static int aeon_config_aneg(struct phy_device *phydev)
{
	bool changed = false;
	int ret = 0;

	if (phydev->autoneg == AUTONEG_DISABLE)
		return as2xxxx_c45_pma_setup_forced(phydev);

	ret = get_speed_from_ethtool(phydev);
	if (ret < 0)
		return ret;
	if (ret > 0)
		changed = true;

	return as2xxxx_c45_check_and_restart_aneg(phydev, changed);
}

static int as2xxxx_read_abilities(struct phy_device *phydev)
{
	int val;

	linkmode_set_bit_array(phy_basic_ports_array,
			       ARRAY_SIZE(phy_basic_ports_array),
			       phydev->supported);

	val = aeon_cl45_read(phydev, 0x7, 0xffe1);
	if (val < 0)
		return val;

	linkmode_mod_bit(ETHTOOL_LINK_MODE_Autoneg_BIT, phydev->supported,
			val & BMSR_ANEGCAPABLE);

	linkmode_mod_bit(ETHTOOL_LINK_MODE_100baseT_Full_BIT, phydev->supported,
			val & BMSR_100FULL);
	linkmode_mod_bit(ETHTOOL_LINK_MODE_100baseT_Half_BIT, phydev->supported,
			val & BMSR_100HALF);
	linkmode_mod_bit(ETHTOOL_LINK_MODE_10baseT_Full_BIT, phydev->supported,
			val & BMSR_10FULL);
	linkmode_mod_bit(ETHTOOL_LINK_MODE_10baseT_Half_BIT, phydev->supported,
			val & BMSR_10HALF);

	if (val & BMSR_ESTATEN) {
		val = aeon_cl45_read(phydev, 0x7, 0xffef);
		if (val < 0)
			return val;

		linkmode_mod_bit(ETHTOOL_LINK_MODE_1000baseT_Full_BIT,
				 phydev->supported, val & ESTATUS_1000_TFULL);
		linkmode_mod_bit(ETHTOOL_LINK_MODE_1000baseT_Half_BIT,
				 phydev->supported, val & ESTATUS_1000_THALF);
		linkmode_mod_bit(ETHTOOL_LINK_MODE_1000baseX_Full_BIT,
				 phydev->supported, val & ESTATUS_1000_XFULL);
	}

	/* This is optional functionality. If not supported, we may get an error
	 * which should be ignored.
	 */
	/* genphy_c45_read_eee_abilities(phydev); */

	return 0;
}

static int aeon_wait_reset_complete(struct phy_device *phydev)
{
	int val;

	return read_poll_timeout(aeon_ipc_get_fw_version, val,
				 val == 0, 10000, 2000000, false, phydev);
}

static int aeon_config_init(struct phy_device *phydev)
{
	int ret = aeon_wait_reset_complete(phydev);
	int cnt = 0;
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return -ENODEV;

	if (ret) {
		do {
			if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
				phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_PTP_CLK, 0x48);

			ret = aeon_firmware_load(phydev);
			/* Sync parity */
			if (ret == 0) {
				ret = aeon_ipc_sync_parity(phydev, phydev->priv);
				if (ret == 0) {
					pr_info("as2xxxx(AN883x) Load Firmware Succ\n");
					break;
				}
			}
			cnt++;
			phy_device_reset(phydev, 1);
			usleep_range(5000, 6000);
			phy_device_reset(phydev, 0);
			usleep_range(5000, 6000);
			pr_info("as2xxxx(AN883x) Load Firmware Again!!\n");
		} while (cnt < FW_LOAD_TRY_NUM);
		if (ret) {
			phydev_err(phydev, "Firmware load failed\n");
			return ret;
		}
		ret = aeon_ipc_sync_parity(phydev, phydev->priv);
		if (ret) {
			phydev_err(phydev, "IPC sync parity failed\n");
			return ret;
		}
		if (phydev->phy_id == PHY_ID_AS21XXX_AN8831) {
			aeon_phy_set_bits_mmd(phydev, MDIO_MMD_VEND1, VEND1_PTP_CLK, VEND1_PTP_CLK_EN);
			as21xxx_set_fast_mdc_timing(phydev);
		} else if (phydev->phy_id == PHY_ID_AS22XXX_AN8833) {
			as22xxx_set_trd_swap(phydev);
		}

		ret = aeon_config_led(phydev);
		if (ret)
			return ret;

		ret = aeon_dpc_ra_enable(phydev);
		if (ret) {
			phydev_err(phydev, "Enable as2xxxx(AN883x) USXGMII failed\n");
			return ret;
		}

		if (phydev->phy_id == PHY_ID_AS22XXX_AN8833) {
			ret = as2xxxx_restart_dpc_fsm(phydev);
			if (ret)
				return ret;
		}
	} else {
		phydev_info(phydev, "Firmware has been loaded!!!\n");
	}

	return 0;
}

static int aeon_get_features(struct phy_device *phydev)
{
	int ret;
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return -ENODEV;

	ret = as2xxxx_read_abilities(phydev);
	if (ret)
		return ret;

	/* AS2xxxx supports 100M/1G/2.5G/5G/10G speed. */
	linkmode_clear_bit(ETHTOOL_LINK_MODE_10baseT_Half_BIT,
			   phydev->supported);
	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
		linkmode_clear_bit(ETHTOOL_LINK_MODE_10baseT_Full_BIT,
				   phydev->supported);
	linkmode_clear_bit(ETHTOOL_LINK_MODE_100baseT_Half_BIT,
			   phydev->supported);
	linkmode_clear_bit(ETHTOOL_LINK_MODE_1000baseT_Half_BIT,
			   phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_100baseT_Full_BIT,
			 phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_1000baseT_Full_BIT,
			 phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_2500baseT_Full_BIT,
			 phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_5000baseT_Full_BIT,
			 phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_10000baseT_Full_BIT,
			 phydev->supported);

	return 0;
}

static int as21xxx_read_mmd(struct phy_device *phydev, int devad,
				u16 regnum)
{
	struct mii_bus *bus = phydev->mdio.bus;
	int val;

	val = __mdiobus_c45_read(bus, phydev->mdio.addr, devad,
				 regnum);

	/* FIXME: verify if it's actually ok to limit this to MII_BMSR */
	__mdiobus_write(bus, 0x0, MII_BMSR, 0x1);

	return val;
}

static int aeon_ipc_dpc_ra_set(struct phy_device *phydev, bool enable, u8 speed)
{
	u16 data[3], ra_enable[1] = {0};
	u16 dbg_cmd;
	int ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831) {
		dbg_cmd = IPC_DPC_RA_SET_CFG;
		ra_enable[0] = (u16)enable;
	} else if (phydev->phy_id == PHY_ID_AS22XXX_AN8833) {
		dbg_cmd = IPC_DPC_SDS_SET_CFG;
		ra_enable[0] = ((u16)speed << 8) | (u16)enable;
	} else {
		return -EINVAL;
	}

	data[0] = (IPC_DBGCMD_DPC << 8) | dbg_cmd;
	data[1] = 2;
	data[2] = 0;
	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_DBGCMD, data, ARRAY_SIZE(data), NULL, 0);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_WBUF, ra_enable, ARRAY_SIZE(ra_enable), NULL, 0);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_POLL, NULL, 0, NULL, 0);
	if (ret < 0)
		return ret;

	return 0;
}

static int aeon_ipc_dpc_ra_get(struct phy_device *phydev, bool *enabled, u8 *speed)
{
	u16 data[3];
	u16 dbg_cmd;
	u16 ret_data[AEON_IPC_DATA_NUM_REGISTERS] = {0};
	int ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
		dbg_cmd = IPC_DPC_RA_GET_CFG;
	else if (phydev->phy_id == PHY_ID_AS22XXX_AN8833)
		dbg_cmd = IPC_DPC_SDS_GET_CFG;
	else
		return -EINVAL;

	data[0] = (IPC_DBGCMD_DPC << 8) | dbg_cmd;
	data[1] = 0;
	data[2] = 0;
	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_DBGCMD, data, ARRAY_SIZE(data), NULL, 0);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_POLL, NULL, 0, NULL, 0);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_RBUF, NULL, 0, ret_data, AEON_IPC_DATA_NUM_REGISTERS);
	if (ret < 0)
		return ret;

	if (enabled != NULL)
		*enabled = !!(ret_data[0] & 0xff);

	if (phydev->phy_id == PHY_ID_AS22XXX_AN8833 && speed != NULL)
		*speed = ret_data[0] >> 8;

	return 0;
}

static unsigned int aeon_inband_caps(struct phy_device *phydev,
					phy_interface_t interface)
{
	return LINK_INBAND_ENABLE | LINK_INBAND_DISABLE;

}

static int aeon_config_inband(struct phy_device *phydev,
				 unsigned int modes)
{
	bool enabled = false;
	u8 speed = 0;
	int ret = 0;
	bool en = (modes == LINK_INBAND_ENABLE);

	ret = aeon_ipc_dpc_ra_get(phydev, &enabled, &speed);
	if (ret < 0)
		return ret;

	phydev_info(phydev,
		    "inband: modes=%u, want_en=%d, cur_enabled=%d, cur_speed=%u, phy_id=0x%08x\n",
		    modes, en, enabled, speed, phydev->phy_id);

	/* Ignore if already in the desired mode */
	if ((modes == LINK_INBAND_ENABLE && enabled) ||
	    (modes == LINK_INBAND_DISABLE && !enabled))
		return 0;

	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831) {
		/* no care speed*/
		ret = aeon_ipc_dpc_ra_set(phydev, en, 0);
	} else if (phydev->phy_id == PHY_ID_AS22XXX_AN8833) {
		ret = aeon_ipc_dpc_ra_set(phydev, en, speed);
	} else {
		return -EINVAL;
	}

	return ret < 0 ? ret : 0;
}

static const char * const as2xxxx_stat_names[AS2XXXX_STAT_CNT] = {
	"eth_rx_pkt",
	"eth_rx_crc",
	"eth_rx_oversize",
	"eth_rx_undersize",
	"sds_tx_pkt",
	"sds_tx_crc",
	"sds_tx_oversize",
	"sds_tx_undersize",
	"sds_rx_pkt",
	"sds_rx_crc",
	"sds_rx_oversize",
	"sds_rx_undersize",
	"eth_tx_pkt",
	"eth_tx_crc",
	"eth_tx_oversize",
	"eth_tx_undersize",
};

static int as2xxxx_get_sset_count(struct phy_device *phydev)
{
	return AS2XXXX_STAT_CNT;
}

static void as2xxxx_get_strings(struct phy_device *phydev, u8 *data)
{
	int i;

	for (i = 0; i < AS2XXXX_STAT_CNT; i++) {
		strscpy(data + i * ETH_GSTRING_LEN,
			as2xxxx_stat_names[i], ETH_GSTRING_LEN);
	}
}

static int aeon_ipc_dpc_stats_get(struct phy_device *phydev, const unsigned int *ret_data)
{
	u16 data[3];
	u16 dbg_cmd;
	int ret;
	unsigned char payload_buf[IPC_PAYLOAD_SIZE];
	unsigned char *p_data;
	unsigned int copy_len, remain, ctr = 0;

	if (!ret_data)
		return -EINVAL;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	if (phydev->phy_id == PHY_ID_AS22XXX_AN8833)
		dbg_cmd = IPC_DBGCMD_DP_PKT_DUMP;
	else
		return -EINVAL;

	data[0] = (IPC_DBGCMD_DPC << 8) | dbg_cmd;
	data[1] = 0;
	data[2] = 0;
	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_DBGCMD, data, ARRAY_SIZE(data), NULL, 0);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_POLL, NULL, 0, NULL, 0);
	if (ret < 0)
		return ret;

	ret = aeon_ipc_sync_parity(phydev, phydev->priv);
	if (ret < 0)
		return ret;

	while (ctr < IPC_DP_DUMP_BYTES) {
		remain = IPC_DP_DUMP_BYTES - ctr;
		copy_len = min_t(unsigned int, remain, IPC_PAYLOAD_SIZE);
		p_data = (unsigned char *)ret_data + ctr;
		ret = aeon_ipc_send_msg(phydev, IPC_CMD_CFG_RBUF, NULL, 0, (unsigned short *)payload_buf, AEON_IPC_DATA_NUM_REGISTERS);
		if (ret < 0)
			return ret;
		memcpy(p_data, payload_buf, copy_len);
		ctr += copy_len;
	}

	return 0;
}

static int as2xxxx_update_stats(struct phy_device *phydev)
{
	int ret;
	unsigned int recv_buf[IPC_DP_DUMP_NUM] = {0};
	struct as2xxxx_priv *priv = phydev->priv;

	ret = aeon_ipc_dpc_stats_get(phydev, recv_buf);
	if (ret < 0) {
		phydev_dbg(phydev, "Failed to fetch stats: %d\n", ret);
		return ret;
	}

	priv->stats[0] = ((u64)recv_buf[17] << 32) | recv_buf[16];
	priv->stats[1] = ((u64)recv_buf[19] << 32) | recv_buf[18];
	priv->stats[2] = recv_buf[22];
	priv->stats[3] = recv_buf[23];

	priv->stats[4] = ((u64)recv_buf[25] << 32) | recv_buf[24];
	priv->stats[5] = ((u64)recv_buf[27] << 32) | recv_buf[26];
	priv->stats[6] = recv_buf[30];
	priv->stats[7] = recv_buf[31];

	priv->stats[8] = ((u64)recv_buf[1] << 32) | recv_buf[0];
	priv->stats[9] = ((u64)recv_buf[3] << 32) | recv_buf[2];
	priv->stats[10] = recv_buf[6];
	priv->stats[11] = recv_buf[7];

	priv->stats[12] = ((u64)recv_buf[9] << 32) | recv_buf[8];
	priv->stats[13] = ((u64)recv_buf[11] << 32) | recv_buf[10];
	priv->stats[14] = recv_buf[14];
	priv->stats[15] = recv_buf[15];

	return ret;
}

static void as2xxxx_get_stats(struct phy_device *phydev,
			      struct ethtool_stats *stats, u64 *data)
{
	struct as2xxxx_priv *priv = phydev->priv;
	int i;

	as2xxxx_update_stats(phydev);

	for (i = 0; i < AS2XXXX_STAT_CNT; i++)
		data[i] = priv->stats[i];
}

/* Tear down the PTP side of the PHY. The AS21xxx entries share this hook;
 * they never get a clock, so everything below short-circuits for them.
 *
 * Order matters: drop mii_ts first so the core stops handing us new skbs,
 * then flush the two workqueues (they touch priv and do IPC), then purge
 * whatever is still queued, and only then release the shared clock.
 */
static void as2xxxx_remove(struct phy_device *phydev)
{
	struct as2xxxx_priv *priv = phydev->priv;
	struct as22xxx_clock *clock;

	if (!priv)
		return;

	/* priv->clock is only ever set by as22xxx_probe(), which is also the
	 * only place that runs INIT_WORK()/skb_queue_head_init() on the fields
	 * below. The AS21xxx entries share this hook but go through
	 * as21xxx_probe(), which leaves all of that zeroed, so bail out before
	 * touching any of it.
	 */
	clock = priv->clock;
	if (!clock)
		return;

	phydev->mii_ts = NULL;

	cancel_work_sync(&priv->tx_ts_work);
	cancel_work_sync(&priv->rx_ts_work);
	skb_queue_purge(&priv->tx_queue);
	skb_queue_purge(&priv->rx_queue);

	as22xxx_clock_get(clock);

	if (clock->chosen == priv) {
		ptp_clock_unregister(clock->ptp_clock);
		clock->chosen = NULL;
	}

	as22xxx_clock_put(clock);

	as2xxxx_debugfs_remove(phydev);
}

static struct phy_driver aeon_drivers[] = {
	{
		/* PHY expose in C45 as 0x7500 0x9410
		 * before firmware is loaded.
		 * This driver entry must be attempted first to load
		 * the firmware and thus update the ID registers.
		 */
		PHY_ID_MATCH_EXACT(PHY_ID_AS21XXX_AN8831),
		.name		= "Aeonsemi AS21xxx(AN8831)",
		.match_phy_device = as21xxx_match_phy_device,
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		.config_init    = aeon_config_init,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.suspend = aeon_phy_suspend,
		.resume = aeon_phy_resume,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21011JB1_AN8831),
		.name		= "Aeonsemi AS21011JB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21011PB1_AN8831),
		.name		= "Aeonsemi AS21011PB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21010PB1_AN8831),
		.name		= "Aeonsemi AS21010PB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21010JB1_AN8831),
		.name		= "Aeonsemi AS21010JB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21210PB1_AN8831),
		.name		= "Aeonsemi AS21210PB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21510JB1_AN8831),
		.name		= "Aeonsemi AS21510JB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21510PB1_AN8831),
		.name		= "Aeonsemi AS21510PB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21511JB1_AN8831),
		.name		= "Aeonsemi AS21511JB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21210JB1_AN8831),
		.name		= "Aeonsemi AS21210JB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS21511PB1_AN8831),
		.name		= "Aeonsemi AS21511PB1(AN8831)",
		.probe		= as21xxx_probe,
		.remove		= as2xxxx_remove,
		.match_phy_device = as21xxx_match_phy_device,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.read_mmd	= as21xxx_read_mmd,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.config_init    = aeon_config_init,
	},
	{
		PHY_ID_MATCH_EXACT(PHY_ID_AS22XXX_AN8833),
		.name		= "Aeonsemi AS22xxx(AN8833)",
		.match_phy_device = as22xxx_match_phy_device,
		.probe		= as22xxx_probe,
		.remove		= as2xxxx_remove,
		.inband_caps	= aeon_inband_caps,
		.config_inband	= aeon_config_inband,
		.read_status	= aeon_read_status,
		.config_aneg = aeon_config_aneg,
		.get_features	= aeon_get_features,
		.config_init    = aeon_config_init,
		.led_brightness_set = aeon_led_brightness_set,
		.led_hw_is_supported = aeon_led_hw_is_supported,
		.led_hw_control_set = aeon_led_hw_control_set,
		.led_hw_control_get = aeon_led_hw_control_get,
		.led_polarity_set = aeon_led_polarity_set,
		/*.flags = PHY_DETACH_NO_HW_RESET,*/
		.suspend = aeon_phy_suspend,
		.resume = aeon_phy_resume,
		.get_sset_count	= as2xxxx_get_sset_count,
		.get_strings	= as2xxxx_get_strings,
		.get_stats	= as2xxxx_get_stats,
	},
};
module_phy_driver(aeon_drivers);

static struct mdio_device_id __maybe_unused aeon_tbl[] = {
	{ PHY_ID_MATCH_VENDOR(PHY_VENDOR_AEONSEMI) },
	{ }
};
MODULE_DEVICE_TABLE(mdio, aeon_tbl);

MODULE_FIRMWARE(AS21XXX_FW_BIN);
MODULE_FIRMWARE(AS22XXX_FW_BIN);
MODULE_DESCRIPTION("Aeonsemi AS2xxxx PHY driver");
MODULE_AUTHOR("Christian Marangi <ansuelsmth@gmail.com>");
MODULE_LICENSE("GPL v2");
MODULE_VERSION(AS2XXXX_DRV_VERSION);
