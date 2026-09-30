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
#define AEON_IPC_DATA_NUM_REGISTERS	8
#define AEON_IPC_DATA_MAX		(AEON_IPC_DATA_NUM_REGISTERS * sizeof(u16))

#define AEON_BOOT_ADDR			0x1000
#define AEON_CPU_BOOT_ADDR		0x2000
#define AEON_CPU_CTRL_FW_LOAD		(BIT(4) | BIT(2) | BIT(1) | BIT(0))
#define AEON_CPU_CTRL_FW_START		BIT(0)
#define AEON_INDIRECT_BUSY_BIT		BIT(13)

#define AEON_BUSY_MAX_RETRY_CNT		5

#define FW_LOAD_TRY_NUM			2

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

static struct an_mdi_cfg __priv_data = { 0 };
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
};

u16 custome_cfg[LED_PARAM] = {LED_LINK_EST, LED_LINK_EST_BLINK_ACT, LED_LINK_EST,
	LED_TX_RX_ACT, LED_LINK_EST_BLINK_ACT, LED_POLARITY_OFF, LED_BLINK_RATE_3_9063Hz};
EXPORT_SYMBOL(custome_cfg);

/*as21xxx patch start*/
static void as21xxx_mdio_patch(struct phy_device *phydev)
{
	mdiobus_write(phydev->mdio.bus, 0x30, 0x1, 0x1);
}
/*as21xxx patch end*/

static void aeon_cu_an_restart(struct phy_device *phydev);
static void aeon_cu_an_set_top_spd(unsigned short top_spd, struct phy_device *phydev);

int aeon_cl45_read(struct phy_device *phydev, int dev_addr,
		   unsigned int phy_reg)
{
	int data;

	data = phy_read_mmd(phydev, dev_addr, phy_reg);
	/*as21xxx patch start*/
	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
		as21xxx_mdio_patch(phydev);
	/*as21xxx patch end*/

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
	val = (u16)ret;
	val = (val & ~mask) | set;
	ret = phy_write_mmd(phydev, devad, regnum, val);

	return ret < 0 ? ret : 0;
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

	return ret < 0 ? ret : 0;
}

static int aeon_phy_clear_bits_mmd(struct phy_device *phydev, int devad,
				   u32 regnum, u16 value)
{
	int ret = 0;
	u16 val = 0;

	ret = aeon_cl45_read(phydev, devad, regnum);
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
	u16 val;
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

	val = aeon_cl45_read(phydev, MDIO_MMD_VEND1,
			     VEND1_GLB_REG_MDIO_INDIRECT_STATUS);
	if (val > 1) {
		phydev_err(phydev, "wrong origin mdio_indirect_status: %x\n", val);
		return -EINVAL;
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
	const char *fw_name;
	int ret;

	if (phydev->phy_id == PHY_ID_AS21XXX_AN8831)
		fw_name = AS21XXX_FW_BIN;
	else if (phydev->phy_id == PHY_ID_AS22XXX_AN8833)
		fw_name = AS22XXX_FW_BIN;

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

	/* Wait for packet to be processed */
	usleep_range(AEON_IPC_DELAY, AEON_IPC_DELAY + 5000);

	/* With no ret_sts, ignore waiting for packet completion
	 * (ipc parity bit sync)
	 */
	if (!ret_sts)
		return 0;

	ret = aeon_ipc_wait_cmd(phydev, curr_parity);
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
		for (i = 0; i < data_len; i++)
			phy_write_mmd(phydev, MDIO_MMD_VEND1, VEND1_IPC_DATA(i),
				      data[i]);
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
	u16 ret;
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
	aeon_ipc_set_led_cfg(custome_cfg[0], custome_cfg[1], custome_cfg[2],
			     custome_cfg[3], custome_cfg[4],
			     custome_cfg[5], custome_cfg[6], phydev);

	return 0;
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

	aeon_config_led(phydev);
	ret = aeon_dpc_ra_enable(phydev);

	as2xxxx_debugfs_init(phydev);
	pr_info("as21xxx debugfs init ok!\n");

	return ret;
}

static int as22xxx_probe(struct phy_device *phydev)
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

	ret = as22xxx_set_trd_swap(phydev);
	if (ret)
		return ret;

	aeon_config_led(phydev);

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

	return 0;
}

static void as2xxxx_remove(struct phy_device *phydev)
{
	as2xxxx_debugfs_remove(phydev);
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
	int lpagb, lpa;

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

	return 0;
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

	if (phydev->autoneg == AUTONEG_ENABLE)
		phy_resolve_aneg_pause(phydev);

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

	if (index > AEON_MAX_LEDS)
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
	u16 hw_mode = 0;

	if (index > AEON_MAX_LEDS)
		return -EINVAL;

	/* 1. find VEND1 event from rules */
	for (i = 0; i < ARRAY_SIZE(as2xxxx_led_supported_pattern); i++) {
		if (as2xxxx_led_supported_pattern[i].pattern == rules) {
			vend_event = as2xxxx_led_supported_pattern[i].val;
			break;
		}
	}

	if (!vend_event)
		return -EINVAL;

	/* 2. find hw mode form VEND1 event */
	for (i = 0; i < ARRAY_SIZE(as2xxxx_led_map); i++) {
		if (as2xxxx_led_map[i].map == vend_event) {
			hw_mode = as2xxxx_led_map[i].mode;
			break;
		}
	}

	if (!hw_mode)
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

	if (index > AEON_MAX_LEDS)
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
		custome_cfg[5] |= (1 << index);

	aeon_ipc_set_led_cfg(custome_cfg[0], custome_cfg[1], custome_cfg[2],
			     custome_cfg[3], custome_cfg[4],
			     custome_cfg[5], custome_cfg[6], phydev);

return 0;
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

		wdata[wdata_count++] = le16_to_cpu(*(unsigned short *)&bytebuf[pos]);
		wdata[wdata_count++] = le16_to_cpu(*(unsigned short *)&bytebuf[pos + 2]);

		pos += MEM_WORD_SIZE;
	}

	remaining = byte_count - pos;
	if (remaining > 0) {
		if (wdata_count + 2 <= MAX_WDATA_SIZE) {
			/* Here we just need padded_bytes once, otherwise we need to read from mem */
			memcpy(padded_bytes, &bytebuf[pos], remaining);

			wdata[wdata_count++] = le16_to_cpu(*(unsigned short *)&padded_bytes[0]);
			wdata[wdata_count++] = le16_to_cpu(*(unsigned short *)&padded_bytes[2]);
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

	phydev->c45_ids.mmds_present |= MDIO_DEVS_PMAPMD | MDIO_DEVS_PCS | MDIO_DEVS_AN;

	/* Read PHY ID to handle firmware loaded or HW reset */
	ret = phy_read_mmd(phydev, MDIO_MMD_PCS, MII_PHYSID1);
	/*as21xxx patch start*/
	as21xxx_mdio_patch(phydev);
	/*as21xxx patch end*/
	if (ret < 0)
		return ret;
	phy_id = ret << 16;

	ret = phy_read_mmd(phydev, MDIO_MMD_PCS, MII_PHYSID2);
	/*as21xxx patch start*/
	as21xxx_mdio_patch(phydev);
	/*as21xxx patch end*/
	if (ret < 0)
		return ret;
	phy_id |= ret;

	pr_info("As21xxx v1.0 Detected ID %x for %x\n", phy_id, phydev->mdio.addr);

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

	aeon_set_default_value(phydev);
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
	return 1;
}

static int as22xxx_match_phy_device(struct phy_device *phydev,
				    const struct phy_driver *phydrv)
{
	struct as2xxxx_priv *priv;
	u16 ret_sts;
	u32 phy_id;
	int ret;
	int cnt = 0;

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

	pr_info("As22xxx Detected ID %x for %x\n", phy_id, phydev->mdio.addr);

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

	aeon_set_default_value(phydev);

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
	return 1;
}

static int as2xxxx_c45_an_disable_aneg(struct phy_device *phydev)
{
	return aeon_phy_clear_bits_mmd(phydev, MDIO_MMD_AN, MDIO_CTRL1,
				       MDIO_AN_CTRL1_ENABLE | MDIO_AN_CTRL1_RESTART);
}

static int as2xxxx_c45_pma_setup_forced(struct phy_device *phydev)
{
	int ctrl1, ctrl2;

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

	phy_write_mmd(phydev, MDIO_MMD_PMAPMD, MDIO_CTRL1, ctrl1);

	phy_write_mmd(phydev, MDIO_MMD_PMAPMD, MDIO_CTRL2, ctrl2);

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

static unsigned short aeon_mdio_read_reg(struct phy_device *phydev, unsigned int reg_addr)
{
	unsigned short val = 0;
	unsigned short dev_addr = (reg_addr >> 17) & 0x1F;
	unsigned short phy_reg = (reg_addr >> 1) & 0xFFFF;

	val = aeon_cl45_read(phydev, dev_addr, phy_reg);
	return val;
}

static unsigned short aeon_get_ipc_status(struct phy_device *phydev)
{
	unsigned short val;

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
	unsigned short sts, opcode, ret_par;
	unsigned short status = 0, par = 0;

	if (ns)
		_to = *ns;
	else
		_to = IPC_TIMEOUT;

	ktime_get_real_ts64(&t1);
	while ((par == 0) || ((status != IPC_STS_CMD_SUCCESS)
						&& (status != IPC_STS_CMD_ERROR))) {

		mdelay(10);
		sts = aeon_get_ipc_status(phydev);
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
	unsigned short cmd, status, ret_size;
	struct device *dev = phydev_dev(phydev);
	unsigned short buf[8] = {0};

	buf[0] = IPC_CMD_CFG_DIRECT;
	if (data_len >= 7)
		data_len = 7;
	memcpy(&buf[1], data, data_len * 2);
	aeon_set_ipc_data_reg(phydev, data_len + 1, buf);
	aeon_ipc_build_cmd(phydev, &cmd, IPC_CMD_CFG_PARAM, 2 * (data_len + 1));
	aeon_send_ipc_cmd(phydev, cmd);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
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

	if (len > 8)
		len = 8;
	for (ii = 0; ii < len; ii++) {
		*(data + ii) = aeon_mdio_read_reg(phydev, IPC_DATA0_BASEADDR +
								  (ii << 1));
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

	/* Get current master/slave config (if needed for your hardware) */
	if (!phydev) {
		pr_err("%s: an883x_dev is NULL!\n", __func__);
		return;
	}
	aeon_cu_an_get_ms_cfg(ms_related_cfg, phydev);
	 /* Only set top speed if configured */
		if (__priv_data.top_spd != 0xF)
			aeon_cu_an_set_top_spd(__priv_data.top_spd, phydev);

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
	unsigned long advertising = *(phydev->advertising);

	pr_info("phydev->advertising = 0x%lx\n", advertising);

	if (advertising & ADVERTISED_10000baseT_Full) {
		__priv_data.top_spd = MDI_CFG_SPD_T10G;
		pr_info("Detected 10Gbps advertising\n");
	} else if ((advertising & (1ULL<<33)) || ((advertising>>32) & (1ULL<<16))) {
		__priv_data.top_spd = MDI_CFG_SPD_T5G;
		 pr_info("Detected 5Gbps advertising\n");
	} else if ((advertising & ADVERTISED_2500baseX_Full) || ((advertising>>32) & ADVERTISED_2500baseX_Full)) {
		__priv_data.top_spd = MDI_CFG_SPD_T2P5G;
		pr_info("Detected 2.5Gbps advertising\n");
	} else if (advertising & ADVERTISED_1000baseT_Full) {
		__priv_data.top_spd = MDI_CFG_SPD_T1G;
		pr_info("Detected 1Gbps advertising\n");
	} else if (advertising & ADVERTISED_100baseT_Full) {
		__priv_data.top_spd = MDI_CFG_SPD_T100;
		pr_info("Detected 100Mbps advertising\n");
	} else if ((advertising & ADVERTISED_10baseT_Full) || (advertising == 0x62c0)) {
		__priv_data.top_spd = MDI_CFG_SPD_T10;
		pr_info("Detected 10Mbps advertising\n");
	} else {
		pr_info("Unknown speed advertised, defaulting to 100Mbps\n");
		__priv_data.top_spd = MDI_CFG_SPD_T100;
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

		aeon_config_led(phydev);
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

	ret = as2xxxx_read_abilities(phydev);
	if (ret)
		return ret;

	/* AS2xxxx supports 100M/1G/2.5G/5G/10G speed. */
	linkmode_clear_bit(ETHTOOL_LINK_MODE_10baseT_Half_BIT,
			   phydev->supported);
	linkmode_clear_bit(ETHTOOL_LINK_MODE_10baseT_Full_BIT,
			   phydev->supported);
	linkmode_clear_bit(ETHTOOL_LINK_MODE_100baseT_Half_BIT,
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
