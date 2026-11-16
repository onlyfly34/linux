// SPDX-License-Identifier: GPL-2.0
/*
 * Driver for Aeonsemi PHY
 *
 * Author: aeonsemi
 *
 * Copyright (C) 2024 Aeonsemi, Inc.
 */
#include <linux/module.h>
#include <linux/delay.h>
#include <linux/debugfs.h>
#include <linux/printk.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/phy.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include "as2xxxx_debugfs.h"
#include "as2xxxx_api.h"
#include <linux/timekeeping.h>
#include <linux/timex.h>
#include <linux/string.h>
#include "../as2xxxx.h"

static const char *IMP_TYPE_STR[CHAN_NUM] = {
	"Null", "Open", "Short", "Load"
};

static const char *ETH_SPEED[6] = {
	"10M", "100M", "1G", "2.5G", "5G", "10G",
};

static const char *SDS_SPEED[6] = {
	"1G_X", "2.5G_X", "5G_R", "10G_R", "2.5G_R", "5G_X",
};

static unsigned short raw_eye_data[EYE_TOTAL_BYTES] = {0};

/******************************************************************************
 * Static Function
 *****************************************************************************/
static int parse_cmd_args(const char *input, struct parsed_cmd *result, int max_args)
{
	char buffer[MAX_BUF];
	char *token, *ptr;
	int count = 0;
	size_t len;

	if (!input || !result || max_args > MAX_ARGS)
		return -EINVAL;

	strscpy(buffer, input, sizeof(buffer));
	buffer[sizeof(buffer) - 1] = '\0';

	/* clear '\n' */
	len = strlen(buffer);
	if (len > 0 && buffer[len - 1] == '\n')
		buffer[len - 1] = '\0';

	ptr = buffer;

	token = strsep(&ptr, " \t\n");
	while (token && *token == '\0')
		token = strsep(&ptr, " \t\n");

	if (!token)
		return -EINVAL;

	strscpy(result->cmd, token, sizeof(result->cmd) - 1);
	result->cmd[sizeof(result->cmd) - 1] = '\0';

	while ((token = strsep(&ptr, " \t\n")) != NULL) {
		if (*token == '\0')
			continue;

		if (count >= max_args) {
			/* too many arguments, reject instead of silent drop */
			return -E2BIG;
		}

		if (kstrtol(token, 0, &result->args[count]) != 0)
			return -EINVAL;

		count++;
	}

	result->argc = count;
	return 0;
}

/* as21xxx specific api start*/
static inline void printk_pkt_chk_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set pkt chk: echo PktChk [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_pkt_chk_cfg\n\n");
}

static inline void printk_mdc_timing_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo MdcTiming [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_mdc_timing\n\n");
}

static inline void printk_auto_eee_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set auto-eee: echo AutoEEE [enable] [idle_th] > /sys/kernel/debug/{MDIOBUS}/aeon_auto_eee_cfg\n\n");
}

static inline void printk_sds_wait_eth_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo SdsWaitEth [sds_waith_eth] > /sys/kernel/debug/{MDIOBUS}/aeon_sds_wait_eth\n\n");
}

static inline void printk_sds_restart_an_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo sdsan > /sys/kernel/debug/{MDIOBUS}/aeon_sds_restart_an\n\n");
}

static inline void printk_tx_power_lvl_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo txgain [val] > /sys/kernel/debug/{MDIOBUS}/aeon_tx_power_lvl\n\n");
}

static inline void printk_sds2nd_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Enable Second Serdes: echo Sds2ndEn [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_sds2nd_enable\n");
	pr_info("Config Second Serdes Equlization: echo Sds2ndEq [vga] [slc] [ctle] [dfe] > /sys/kernel/debug/{MDIOBUS}/aeon_sds2nd_eq_cfg\n");
	pr_info("Config Second Serdes PCS Mode and Datarate: echo Sds2ndMode [pcsMode] [sdsSpd] > /sys/kernel/debug/{MDIOBUS}/aeon_sds2nd_mode_cfg\n");
}

static inline void printk_sds2nd_eye_diagram_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo eyescan > /sys/kernel/debug/{MDIOBUS}/aeon_sds2nd_eye_diagram_data\n");
	pr_info("echo eyeshow > /sys/kernel/debug/{MDIOBUS}/aeon_sds2nd_eye_diagram_data\n");
}

static inline void printk_normal_retrain_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo nr [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_normal_retrain\n\n");
}

static inline void printk_auto_link_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo AutoLinkEna [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_auto_link\n");
	pr_info("echo AutoLinkCfg [linktype] > /sys/kernel/debug/{MDIOBUS}/aeon_auto_link\n\n");
}

static inline void printk_sds_txfir_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo SdsTxFir [pre] [main] [post] > /sys/kernel/debug/{MDIOBUS}/aeon_sds_txfir\n\n");
}

static inline void printk_ra_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo ra_mode [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_ra_mode\n\n");
	pr_info("echo ra_get > /sys/kernel/debug/{MDIOBUS}/aeon_ra_mode\n\n");
}

static inline void as21xxx_printk_dbg_dump_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo cnt > /sys/kernel/debug/{MDIOBUS}/aeon_dbg_dump\n\n");
	pr_info("echo clr > /sys/kernel/debug/{MDIOBUS}/aeon_dbg_dump\n\n");
	pr_info("echo mse > /sys/kernel/debug/{MDIOBUS}/aeon_dbg_dump\n\n");
	pr_info("echo sds > /sys/kernel/debug/{MDIOBUS}/aeon_dbg_dump\n\n");
}

/* as21xxx specific api end*/

/* as22xxx specific api start*/
static inline void printk_dpc_fc_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo FcCfg > /sys/kernel/debug/{MDIOBUS}/aeon_dpc_fc\n");
	pr_info("echo FcGet > /sys/kernel/debug/{MDIOBUS}/aeon_dpc_fc\n\n");
}

static inline void printk_dpc_eee_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo eee_mode [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_eee_mode\n");
	pr_info("echo eee_mode_get > /sys/kernel/debug/{MDIOBUS}/aeon_eee_mode\n\n");
}

static inline void printk_buffer_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo buffer_mode [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_buffer_mode\n");
	pr_info("echo buffer_mode_get > /sys/kernel/debug/{MDIOBUS}/aeon_buffer_mode\n\n");
}

static inline void printk_eee_clk_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo eee_clk [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_eee_clk\n\n");
}

static inline void printk_sds_eq_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo sds_eq [vga] [slc] [ctle] [dfe] [ffe] > /sys/kernel/debug/{MDIOBUS}/aeon_sds_eq\n");
	pr_info("echo sds_eq_get > /sys/kernel/debug/{MDIOBUS}/aeon_sds_eq\n\n");
}

static inline void printk_i2c_enable_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo IIC [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_i2c_enable\n");
}

static inline void printk_fifofull_th_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo fifofull [enable] [rx_th] [tx_th] > /sys/kernel/debug/{MDIOBUS}/aeon_fifofull_th\n");
	pr_info("echo fifofull_get > /sys/kernel/debug/{MDIOBUS}/aeon_fifofull_th\n");
}

static inline void as22xxx_printk_dbg_dump_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo dbg_info > /sys/kernel/debug/{MDIOBUS}/aeon_dbg_dump\n\n");
	pr_info("echo dbg_cnt_clr > /sys/kernel/debug/{MDIOBUS}/aeon_dbg_dump\n\n");
}

static inline void printk_testmode5_gain_idx_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo gain [idx] > /sys/kernel/debug/{MDIOBUS}/aeon_tm5_gain\n\n");
}

static inline void printk_clk_50M_input_sel_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo clk_input [val] > /sys/kernel/debug/{MDIOBUS}/aeon_clk_50M_input_sel\n\n");
}

static inline void printk_power_mode_sel_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo pwr_mode [val] > /sys/kernel/debug/{MDIOBUS}/aeon_power_mode_sel\n\n");
}

static inline void printk_sds_rx_losvth_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo sds_rx_losvth [val] > /sys/kernel/debug/{MDIOBUS}/aeon_set_sds_rx_losvth\n\n");
}

static inline void printk_sds_pol_rvt_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo sds_pol_rvt [tx] [rx] > /sys/kernel/debug/{MDIOBUS}/aeon_set_sds_pol_rvt\n\n");
}

static inline void printk_100bt_tm_adj_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo adj [val] > /sys/kernel/debug/{MDIOBUS}/aeon_set_100bt_tm_adj, val range: [-8,7]\n\n");
}

static inline void printk_set_geng_single_spd_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo single_spd [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_set_geng_single_spd\n\n");
}

static inline void printk_synce_enable_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo synce_enable [enable] [run] > /sys/kernel/debug/{MDIOBUS}/aeon_synce_enable\n\n");
	pr_info("echo synce_enable_get > /sys/kernel/debug/{MDIOBUS}/aeon_synce_enable\n\n");
}

static inline void printk_synce_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo synce_mode [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_synce_mode\n\n");
	pr_info("echo synce_mode_get > /sys/kernel/debug/{MDIOBUS}/aeon_synce_mode\n\n");
}

static inline void printk_synce_output_clk_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo synce_jtcl [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_synce_output_clk\n\n");
	pr_info("echo synce_wo_jtcl [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_synce_output_clk\n\n");
	pr_info("echo synce_lock_ignore [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_synce_output_clk\n\n");
}

static inline void printk_10Base_Te_test_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo 10MTest [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_10BaseT_test\n\n");
}

static inline void printk_set_stable_gphy_data_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo stable_gphy [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_set_stable_gphy_data_mode\n\n");
}
/* as22xxx specific api end*/

#ifdef DUAL_FLASH
static inline void printk_sys_dual_flash(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo flash [include_bootloader] > /sys/kernel/debug/{MDIOBUS}/aeon_burn_flash_image\n\n");
}

static inline void printk_erase_flash(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo erase [flash_addr] [size] > /sys/kernel/debug/{MDIOBUS}/aeon_erase_flash\n\n");
}
#endif

static inline void printk_traffic_loopback_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo sds > /sys/kernel/debug/{MDIOBUS}/aeon_traffic_loopback\n\n");
	pr_info("echo eth > /sys/kernel/debug/{MDIOBUS}/aeon_traffic_loopback\n\n");
}

static inline void printk_force_speed_usage(struct phy_device *phydev)
{
	pr_info("================Please input:===================\n");
	pr_info("Set 10G FD: echo 10Gbps > /sys/kernel/debug/{MDIOBUS}/aeon_set_speed_mode\n");
	pr_info("Set 5G FD: echo 5Gbps > /sys/kernel/debug/{MDIOBUS}/aeon_set_speed_mode\n");
	pr_info("Set 2.5G FD: echo 2.5Gbps > /sys/kernel/debug/{MDIOBUS}/aeon_set_speed_mode\n");
	pr_info("Set 1G FD: echo 1Gbps   > /sys/kernel/debug/{MDIOBUS}/aeon_set_speed_mode\n");
	pr_info("Set 100M FD: echo 100Mbps > /sys/kernel/debug/{MDIOBUS}/aeon_set_speed_mode\n\n");
	if (phy_is_as22xxx(phydev))
		pr_info("Set 10M FD: echo 10Mbps > /sys/kernel/debug/{MDIOBUS}/aeon_set_speed_mode\n\n");
}

static inline void printk_restart_an_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Restart AN: echo RestartAN > /sys/kernel/debug/{MDIOBUS}/aeon_restart_an\n");
}

static inline void printk_mdi_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set FastRetrain: echo FastRetrain [speed] [thp_bypass]> /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set EEE: echo EEE [speed] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set AeonOUI: echo AeonOUI [pbo_option]> /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set Manual M/S enable: echo ManualMS [value] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set M/S: echo SetMS [value] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set Port Type: echo PortType [value] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set SmartSpd: echo Smartspd [en] [retry_limit] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set Trd Swap: echo TrdSwap [en] [value] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n");
	pr_info("Set CFR: echo CFR [value] > /sys/kernel/debug/{MDIOBUS}/aeon_set_mdi_cfg\n\n");
}

static inline void printk_sds_pcs_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set sds pcs cfg: echo SdsPcs [pcsMode] [sdsSpd] > /sys/kernel/debug/{MDIOBUS}/aeon_set_sds_pcs_cfg\n");
	pr_info("echo get > /sys/kernel/debug/{MDIOBUS}/aeon_set_sds_pcs_cfg\n");
}

static inline void printk_sds_pma_cfg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set sds pma: echo SdsPma [vga_adapt] [ctle_adapt] [dfe_adapt] [slc_adapt]> /sys/kernel/debug/{MDIOBUS}/aeon_set_sds_pma_cfg\n\n");
}

static inline void printk_get_fw_version_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Get fw version: echo ver > /sys/kernel/debug/{MDIOBUS}/aeon_fw_version\n\n");
}

static inline void printk_temp_monitor_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set temperature monitor: echo temp [subcommand] [param] > /sys/kernel/debug/{MDIOBUS}/aeon_temp_monitor\n\n");
}

static inline void printk_set_led_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set led: echo led [led0] [led1] [led2] [led3] [led4] [polarity] [blink] > /sys/kernel/debug/{MDIOBUS}/aeon_set_led\n\n");
}

static inline void printk_sys_reboot_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Reboot: echo reboot > /sys/kernel/debug/{MDIOBUS}/aeon_set_sys_reboot\n\n");
}

static inline void printk_read_reg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo ReadReg [dev_addr] [phy_reg] > /sys/kernel/debug/{MDIOBUS}/aeon_read_reg\n\n");
}

static inline void printk_write_reg_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo WriteReg [dev_addr] [phy_reg] [value] > /sys/kernel/debug/{MDIOBUS}/aeon_write_reg\n\n");
}

static inline void printk_eth_status_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo ethstatus > /sys/kernel/debug/{MDIOBUS}/aeon_get_eth_status\n\n");
}

static inline void printk_phy_enable_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo phyenable [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_phy_enable\n");
	pr_info("echo get > /sys/kernel/debug/{MDIOBUS}/aeon_phy_enable\n\n");
}

static inline void printk_test_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("Set NG testmode: echo ngtest [speed] [test_mode] [test_tone(if test_mode == 4)] > /sys/kernel/debug/{MDIOBUS}/aeon_test_mode\n");
	pr_info("Set 1G testmode: echo 1gtest [test_mode] > /sys/kernel/debug/{MDIOBUS}/aeon_test_mode\n");
	pr_info("Set 100M testmode: echo 100mtest > /sys/kernel/debug/{MDIOBUS}/aeon_test_mode\n\n");
}

static inline void printk_tx_fullscale_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo txfullscale [speed] [val0 val1 val2 val3] > /sys/kernel/debug/{MDIOBUS}/aeon_tx_fullscale\n");
	pr_info("echo get > /sys/kernel/debug/{MDIOBUS}/aeon_tx_fullscale\n\n");
}

static inline void printk_wol_ctrl_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo wolctrl [value0] [value1] [value2] [value3]> /sys/kernel/debug/{MDIOBUS}/aeon_wol_ctrl\n\n");
}

static inline void printk_smi_ctrl_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo smicommand [value0] [value1]> /sys/kernel/debug/{MDIOBUS}/aeon_smi_command\n\n");
}

static inline void printk_set_irq_en_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo setirqen [value0] [value1] [value2] [value3] > /sys/kernel/debug/{MDIOBUS}/aeon_setirq_en\n\n");
}

static inline void printk_set_irq_clr_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo setirqclr [value0] > /sys/kernel/debug/{MDIOBUS}/aeon_setirq_clr\n\n");
}

static inline void printk_query_irq_status_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo queryirq > /sys/kernel/debug/{MDIOBUS}/aeon_query_irq\n\n");
}

static inline void printk_cable_diag_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo chanlen > /sys/kernel/debug/{MDIOBUS}/aeon_cable_diag\n");
	pr_info("echo ppmofst > /sys/kernel/debug/{MDIOBUS}/aeon_cable_diag\n");
	pr_info("echo snrmargin > /sys/kernel/debug/{MDIOBUS}/aeon_cable_diag\n");
	pr_info("echo chanskew > /sys/kernel/debug/{MDIOBUS}/aeon_cable_diag\n");
	pr_info("echo set [mode] > /sys/kernel/debug/{MDIOBUS}/aeon_cable_diag\n");
	pr_info("echo get > /sys/kernel/debug/{MDIOBUS}/aeon_cable_diag\n\n");
}

static inline void printk_sds_eye_diagram_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo eyescan > /sys/kernel/debug/{MDIOBUS}/aeon_eye_diagram_data\n");
	pr_info("echo eyeshow > /sys/kernel/debug/{MDIOBUS}/aeon_eye_diagram_data\n");
}

static inline void printk_force_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo force100M [duplex] > /sys/kernel/debug/{MDIOBUS}/aeon_force_mode\n\n");
}

static inline void printk_parallel_det_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo paradet [enable] > /proc/tc3162/aeon_parallel_det\n\n");
}

static inline void printk_force_mdi_mode_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo mdi [val] > /sys/kernel/debug/{MDIOBUS}/aeon_force_mdi_mode\n\n");
}

static inline void printk_phylog_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo readlog > /sys/kernel/debug/{MDIOBUS}/aeon_read_log\n\n");
	pr_info("echo cleanlog > /sys/kernel/debug/{MDIOBUS}/aeon_read_log\n\n");
}

static inline void printk_enable_an_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo enableAN [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_enable_an\n\n");
}

static inline void printk_sds_restart_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo sds [sds_id] > /sys/kernel/debug/{MDIOBUS}/aeon_sds_restart\n\n");
}

static inline void printk_ptp_enable_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo ptp [enable] > /sys/kernel/debug/{MDIOBUS}/aeon_ptp_enable\n\n");
}

static inline void printk_ptp_ms_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo ptp [ms] > /sys/kernel/debug/{MDIOBUS}/aeon_ptp_ms\n\n");
}

static inline void printk_ptp_simplified_usage(void)
{
	pr_info("================Please input:===================\n");
	pr_info("echo ptp [ptp_enable] [synce_enable] > /sys/kernel/debug/{MDIOBUS}/aeon_ptp_simplified\n\n");
}
/******************************************************************************
 * Debugfs Function API
 *****************************************************************************/
/* as21xxx specific api start*/
static ssize_t aeon_pkt_chk_cfg_read_proc(struct file *file, char __user *buf,
					  size_t size, loff_t *ppos)
{
	printk_pkt_chk_cfg_usage();
	return 0;
}

static ssize_t aeon_pkt_chk_cfg_write_proc(struct file *file,
					   const char __user *buffer, size_t count,
					   loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "PktChk")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_pkt_chk_cfg(cmdinfo.args[0], phydev);
		pr_info("Set Pkt Checker successfully!\n");
	} else {
		printk_pkt_chk_cfg_usage();
	}

	return count;
}

static ssize_t aeon_mdc_timing_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_mdc_timing_usage();
	return 0;
}

static ssize_t aeon_mdc_timing_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "MdcTiming")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		if (cmdinfo.args[0] == 1) {
			phy_write_mmd(phydev, 0x1E, 0x53, 0xFFFF);
			phy_write_mmd(phydev, 0x1E, 0x54, 0xFFFF);
			phy_write_mmd(phydev, 0x1E, 0x55, 0xFFFF);
		} else {
			phy_write_mmd(phydev, 0x1E, 0x53, 0x0);
			phy_write_mmd(phydev, 0x1E, 0x54, 0x0);
			phy_write_mmd(phydev, 0x1E, 0x55, 0x0);
		}
		pr_info("Set MDC timing successfully!\n");
	} else {
		printk_mdc_timing_usage();
	}

	return count;
}

static ssize_t aeon_auto_eee_cfg_read_proc(struct file *file, char __user *buf,
					   size_t size, loff_t *ppos)
{
	printk_auto_eee_cfg_usage();
	return 0;
}

static ssize_t aeon_auto_eee_cfg_write_proc(struct file *file,
					    const char __user *buffer,
					    size_t count,
					    loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "AutoEEE")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_auto_eee_cfg(cmdinfo.args[0], cmdinfo.args[1], phydev);
		pr_info("Set Auto EEE successfully!\n");
	} else {
		printk_auto_eee_cfg_usage();
	}

	return count;
}

static ssize_t aeon_sds_wait_eth_cfg_read_proc(struct file *file, char __user *buf,
					       size_t size, loff_t *ppos)
{
	printk_sds_wait_eth_cfg_usage();
	return 0;
}

static ssize_t aeon_sds_wait_eth_cfg_write_proc(struct file *file,
						const char __user *buffer,
						size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "SdsWaitEth")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_sds_wait_eth_cfg(cmdinfo.args[0], phydev);
		pr_info("Set Sds wait Eth cfg successfully!\n");
	} else {
		printk_sds_wait_eth_cfg_usage();
	}

	return count;
}

static ssize_t aeon_sds_restart_an_read_proc(struct file *file, char __user *buf,
					     size_t size, loff_t *ppos)
{
	printk_sds_restart_an_usage();

	return 0;
}

static ssize_t aeon_sds_restart_an_write_proc(struct file *file,
					      const char __user *buffer, size_t count,
					      loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "sdsan")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_sds_restart_an(phydev);
		pr_info("Restart sds AN successfully!\n");
	} else {
		printk_sds_restart_an_usage();
	}

	return count;
}

static ssize_t aeon_tx_power_lvl_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_tx_power_lvl_usage();

	return 0;
}

static ssize_t aeon_tx_power_lvl_write_proc(struct file *file, const char __user *buffer,
					    size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "txgain")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_set_tx_power_lvl(cmdinfo.args[0], phydev);
		pr_info("Set TX power level successfully!\n");
	} else {
		printk_tx_power_lvl_usage();
	}

	return count;
}

static ssize_t aeon_sds2nd_enable_read_proc(struct file *file, char __user *buffer,
					    size_t count, loff_t *pos)
{
	printk_sds2nd_cfg_usage();

	return 0;
}

static ssize_t aeon_sds2nd_enable_write_proc(struct file *file, const char __user *buffer,
					     size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "Sds2ndEn")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_sds2nd_enable(cmdinfo.args[0], phydev);
	} else {
		printk_sds2nd_cfg_usage();
	}

	return count;
}

static ssize_t aeon_sds2nd_eq_read_proc(struct file *file, char __user *buffer,
					size_t count, loff_t *pos)
{
	printk_sds2nd_cfg_usage();
	return 0;
}

static ssize_t aeon_sds2nd_eq_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 4) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "Sds2ndEq")) {
		if (cmdinfo.argc != 4)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_sds2nd_eq_cfg(cmdinfo.args[0],
				   cmdinfo.args[1],
				   cmdinfo.args[2],
				   cmdinfo.args[3],
				   phydev);
	} else {
		printk_sds2nd_cfg_usage();
	}

	return count;
}

static ssize_t aeon_sds2nd_mode_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	printk_sds2nd_cfg_usage();
	return 0;
}

static ssize_t aeon_sds2nd_mode_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "Sds2ndMode")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_sds2nd_mode_cfg(cmdinfo.args[0], cmdinfo.args[1], 0, phydev);
	} else {
		printk_sds2nd_cfg_usage();
	}

	return count;
}

static ssize_t aeon_sds2nd_eye_diagram_read_proc(struct file *file, char __user *buffer,
						 size_t count, loff_t *pos)
{
	printk_sds2nd_eye_diagram_usage();

	return 0;
}

static ssize_t aeon_sds2nd_eye_diagram_write_proc(struct file *file, const char __user *buffer,
						  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 }, buf[PRINT_CHUNK] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short ii, grp, offset = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "eyescan")) {
		for (grp = 0; grp < EYE_GRPS ; ++grp) {
			aeon_ipc_sync_parity(phydev);
			aeon_ipc_eye_scan(1, grp, &raw_eye_data[grp * EYE_STRIDE], phydev);
			msleep(1000);
			aeon_ipc_sync_parity(phydev);
			aeon_ipc_eye_scan(1, grp, &raw_eye_data[grp * EYE_STRIDE], phydev);
		}
	} else if (!strcmp(cmdinfo.cmd, "eyeshow")) {
		pr_info("RAW EYE data:\n");
		for (ii = 0; ii < EYE_TOTAL_BYTES; ii++) {
			if ((ii + 1) % 16 == 0) {
				pr_info("%s\n", buf);
				offset = 0;
				memset(buf, 0, sizeof(buf));
			}
			offset += snprintf(buf + offset, sizeof(buf) - offset,
					   "0x%04x ", raw_eye_data[ii]);
		}
		if (offset > 0)
			pr_info("%s\n", buf);
		else
			pr_info("\n");

		memset(raw_eye_data, 0, EYE_TOTAL_BYTES * sizeof(unsigned short));
	} else {
		printk_sds2nd_eye_diagram_usage();
	}

	return count;
}

static ssize_t aeon_normal_retrain_read_proc(struct file *file, char __user *buffer,
					     size_t count, loff_t *pos)
{
	printk_normal_retrain_usage();
	return 0;
}

static ssize_t aeon_normal_retrain_write_proc(struct file *file, const char __user *buffer,
					      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "nr")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_normal_retrain_cfg(cmdinfo.args[0], phydev);
		pr_info("Set normal retrain successfully!\n");
	} else {
		printk_normal_retrain_usage();
	}

	return count;
}

static ssize_t aeon_auto_link_read_proc(struct file *file, char __user *buffer,
					size_t count, loff_t *pos)
{
	printk_auto_link_usage();

	return 0;
}

static ssize_t aeon_auto_link_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char enable = 0;
	unsigned char link_type = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "AutoLinkEna")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		enable = cmdinfo.args[0];
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_auto_link_ena(enable, phydev);
	} else if (!strcmp(cmdinfo.cmd, "AutoLinkCfg")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		link_type = cmdinfo.args[0];
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_auto_link_cfg(link_type, phydev);
	} else {
		printk_auto_link_usage();
	}

	return count;
}

static ssize_t aeon_sds_txfir_read_proc(struct file *file, char __user *buffer,
					size_t count, loff_t *pos)
{
	printk_sds_txfir_usage();
	return 0;
}

static ssize_t aeon_sds_txfir_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short pre, main_val, post;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 3) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "SdsTxFir")) {
		if (cmdinfo.argc != 3)
			return -EINVAL;
		pre = cmdinfo.args[0];
		main_val = cmdinfo.args[1];
		post = cmdinfo.args[2];
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_sds_txfir(0, pre, main_val, post, phydev);
	} else {
		printk_sds_txfir_usage();
	}

	return count;
}

static ssize_t aeon_ra_mode_read_proc(struct file *file, char __user *buffer,
				      size_t count, loff_t *pos)
{
	printk_ra_mode_usage();

	return 0;
}

static ssize_t aeon_ra_mode_write_proc(struct file *file, const char __user *buffer,
				       size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char ra_cfg[16] = {0};
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "ra_mode")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ra_mode_shift(cmdinfo.args[0], phydev);
		pr_info("aeon set ra cfg successfully\r\n");
	} else if (!strcmp(cmdinfo.cmd, "ra_get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ra_mode_get(ra_cfg, phydev);
		pr_info("aeon get ra cfg %d\r\n", ra_cfg[0]);
	} else {
		printk_ra_mode_usage();
	}

	return count;
}

static ssize_t as21xxx_dbg_dump_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	as21xxx_printk_dbg_dump_usage();

	return 0;
}

static ssize_t as21xxx_dbg_dump_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	unsigned short val = 0;
	unsigned char mse = 0;
	unsigned char pwr = 0;
	unsigned char speed = 0;
	unsigned char link_status = 0;
	unsigned int addr = 0;
	unsigned char ch = 0;
	unsigned short top = 0;
	struct parsed_cmd cmdinfo = {0};
	unsigned int recv_buf[IPC_DBG_DUMP_NUM] = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "clr")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_cnt_clr(phydev);
	} else if (!strcmp(cmdinfo.cmd, "cnt")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_cnt_dump(recv_buf, phydev);
		pr_info("ERR_BLk     : %d\n", recv_buf[0]);
		pr_info("BER_CNT     : %d\n", recv_buf[1]);
		pr_info("HI_BER      : %d\n", recv_buf[2]);
		pr_info("CFR_CNT     : %d\n", recv_buf[3]);
		pr_info("CU_AN_CNT   : %d\n", recv_buf[4]);
		pr_info("LDPC_ERR    : %d\n", recv_buf[5]);
		pr_info("ETH_CRC_ERR : %d\n", recv_buf[6]);
		pr_info("SDS_CRC_ERR : %d\n", recv_buf[7]);
	} else if (!strcmp(cmdinfo.cmd, "mse")) {
		val = aeon_cl45_read(phydev, 0x7, 0x8005);
		link_status = ((val & 0xF000) >> 12) == 9;
		if (link_status == 0) {
			pr_info("Link is down\n");
		} else {
			val = aeon_cl45_read(phydev, 0x1E, 0x4002);
			speed = val & 0xFF;
			if (0x3 == speed || 0x5 == speed || 0x9 == speed) {
				val = aeon_cl45_read(phydev, 0x1,  0xc2aa);
				pr_info("CH_0 : MSE %d\n", val);
				val = aeon_cl45_read(phydev, 0x1,  0xc2ab);
				pr_info("CH_1 : MSE %d\n", val);
				val = aeon_cl45_read(phydev, 0x1,  0xcaaa);
				pr_info("CH_2 : MSE %d\n", val);
				val = aeon_cl45_read(phydev, 0x1,  0xcaab);
				pr_info("CH_3 : MSE %d\n", val);
			} else if (speed == 0x10  || speed == 0x20) {
				addr = 0x99ae;
				for (ch = 0; ch < 4; ch++) {
					val = aeon_cl45_read(phydev, 0x1, addr + ch);
					mse = val & 0xff;
					pwr = (val >> 8) & 0xff;
					pr_info("CH_%d : PWR %d MSE %d\n", ch, pwr, mse);
				}
			}
		}
	} else if (!strcmp(cmdinfo.cmd, "sds")) {
		pr_info("SerDes State:\n");
		val = aeon_cl45_read(phydev, 0x1e, 0x0002);
		top = val;
		aeon_cl45_write(phydev, 0x1e, 0x0002, val | 0x8000);
		val = aeon_cl45_read(phydev, 0x3, 0x0020);
		pr_info("  PCS_STAT1    : 0x%04x\n", val);
		val = aeon_cl45_read(phydev, 0x3, 0x0021);
		pr_info("  PCS_STAT2    : 0x%04x\n", val);
		aeon_cl45_write(phydev, 0x1, 0x80e3, 0xFFFF);
		val = aeon_cl45_read(phydev, 0x1, 0x80e3);
		pr_info("  PMA_INTR_FLAG: 0x%04x\n", val);
		val = aeon_cl45_read(phydev, 0x1, 0x80e4);
		pr_info("  PMA_INTR_RAW : 0x%04x\n", val);
		val = aeon_cl45_read(phydev, 0x7, 0xFFE4);
		pr_info("  USXGMII_MII4 : 0x%04x\n", val);
		val = aeon_cl45_read(phydev, 0x7, 0xFFE5);
		pr_info("  USXGMII_MII5 : 0x%04x\n", val);
		val = aeon_cl45_read(phydev, 0x7, 0x8002);
		pr_info("  USXGMII_STAT : 0x%04x\n", val);
		aeon_cl45_write(phydev, 0x1e, 0x0002, top);
	} else {
		as21xxx_printk_dbg_dump_usage();
	}

	return count;
}
/* as21xxx specific api end*/

/* as22xxx specific api start*/
static ssize_t aeon_dpc_fc_read_proc(struct file *file, char __user *buffer,
				     size_t count, loff_t *pos)
{
	printk_dpc_fc_usage();
	return 0;
}

static ssize_t aeon_dpc_fc_write_proc(struct file *file, const char __user *buffer,
				      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char enable[16] = {0};
	unsigned char pcs_sel = 0, sds_spd = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "FcCfg")) {
		aeon_ipc_sync_parity(phydev);
		aeon_sds_pcs_get_cfg(&pcs_sel, &sds_spd, phydev);
		aeon_ipc_sync_parity(phydev);
		if (pcs_sel == 0)
			aeon_dpc_fc_cfg(1, phydev);
		else
			aeon_dpc_fc_cfg(0, phydev);
		pr_info("Dpc Fc Write successfully\r\n");
	} else if (!strcmp(cmdinfo.cmd, "FcGet")) {
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_fc_cfg_get(enable, phydev);
		pr_info("FcCfg Enable: %d\n", enable[0]);
	} else {
		printk_dpc_fc_usage();
	}

	return count;
}

static ssize_t aeon_dpc_eee_mode_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_dpc_eee_mode_usage();

	return 0;
}

static ssize_t aeon_dpc_eee_mode_write_proc(struct file *file, const char __user *buffer,
					    size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char eee_mode[16] = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "eee_mode")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		eee_mode[0] = cmdinfo.args[0];
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_eee_mode(eee_mode[0], phydev);
		pr_info("Dpc EEE Mode Write successfully\r\n");
	} else if (!strcmp(cmdinfo.cmd, "eee_mode_get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_eee_mode_get(eee_mode, phydev);
		pr_info("Dpc EEE Mode mode: %d\n", eee_mode[0]);
	} else {
		printk_dpc_eee_mode_usage();
	}

	return count;
}

static ssize_t aeon_dpc_buffer_mode_read_proc(struct file *file, char __user *buffer,
					      size_t count, loff_t *pos)
{
	printk_buffer_mode_usage();

	return 0;
}

static ssize_t aeon_dpc_buffer_mode_write_proc(struct file *file, const char __user *buffer,
					       size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char buffer_mode[16] = {0}, eee_mode[16] = {0};
	unsigned char pcs_sel = 0, sds_spd = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "buffer_mode")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		buffer_mode[0] = cmdinfo.args[0];
		aeon_ipc_sync_parity(phydev);
		aeon_sds_pcs_get_cfg(&pcs_sel, &sds_spd, phydev);
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_eee_mode_get(eee_mode, phydev);
		if (pcs_sel == 0)
			aeon_dpc_buffer_mode(1, phydev);
		else if (eee_mode[0] == 1)
			aeon_dpc_buffer_mode(1, phydev);
		else
			aeon_dpc_buffer_mode(buffer_mode[0], phydev);
		pr_info("Buffer Mode Write successfully\n");
	} else if (!strcmp(cmdinfo.cmd, "buffer_mode_get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_buffer_mode_get(buffer_mode, phydev);
		pr_info("Buffer Mode Read: %d\n", buffer_mode[0]);
	} else {
		printk_buffer_mode_usage();
	}

	return count;
}

static ssize_t aeon_eee_clk_read_proc(struct file *file, char __user *buffer,
				      size_t count, loff_t *pos)
{
	printk_eee_clk_usage();

	return 0;
}

static ssize_t aeon_eee_clk_write_proc(struct file *file, const char __user *buffer,
				       size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char eee_clk, eee_mode[16] = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "eee_clk")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		eee_clk = cmdinfo.args[0];
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_eee_mode_get(eee_mode, phydev);
		aeon_ipc_sync_parity(phydev);
		if (eee_mode[0] == 2) {
			aeon_dpc_eee_clk_mode(eee_clk, phydev);
		} else {
			eee_clk = 0;
			aeon_dpc_eee_clk_mode(eee_clk, phydev);
		}
		pr_info("EEE Clk  %d Write successfully\n", eee_clk);
	} else {
		printk_eee_clk_usage();
	}

	return count;
}

static ssize_t aeon_sds_eq_read_proc(struct file *file, char __user *buffer,
				     size_t count, loff_t *pos)
{
	printk_sds_eq_usage();

	return 0;
}

static ssize_t aeon_sds_eq_write_proc(struct file *file, const char __user *buffer,
				      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char vga, slc, ctle, dfe, ffe;
	unsigned char cfg[5] = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 5) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "sds_eq")) {
		if (cmdinfo.argc != 5)
			return -EINVAL;

		vga = cmdinfo.args[0];
		slc = cmdinfo.args[1];
		ctle = cmdinfo.args[2];
		dfe = cmdinfo.args[3];
		ffe = cmdinfo.args[4];
		aeon_ipc_sync_parity(phydev);
		aeon_dpc_eq_cfg(vga, slc, ctle, dfe, ffe, phydev);
		pr_info("Sds Eq Write successfully\n");
	} else if (!strcmp(cmdinfo.cmd, "sds_eq_get")) {
		aeon_dpc_eq_cfg_get(cfg, phydev);
		pr_info("Sds Eq Vga: %d, Slc %d, Ctle %d, Dfe %d, Ffe %d\r\n",
			cfg[0], cfg[1], cfg[2], cfg[3], cfg[4]);
	} else {
		printk_sds_eq_usage();
	}

	return count;
}

static ssize_t aeon_i2c_enable_read_proc(struct file *file, char __user *buffer,
					 size_t count, loff_t *pos)
{
	printk_i2c_enable_usage();

	return 0;
}

static ssize_t aeon_i2c_enable_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	unsigned short reg = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "IIC")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		if (cmdinfo.args[0] == 0) {
			reg = aeon_cl45_read(phydev, 30, 2);
			reg &= 0xe7ff;
			reg |= 0x1000;
			aeon_cl45_write(phydev, 30, 2, reg);
		} else if (cmdinfo.args[0] == 1) {
			reg = aeon_cl45_read(phydev, 30, 2);
			reg &= 0xe7ff;
			reg |= 0x800;
			aeon_cl45_write(phydev, 30, 2, reg);
		} else {
			printk_i2c_enable_usage();
		}

		pr_info("IIC enable/disable write successfully\r\n");
	} else {
		printk_i2c_enable_usage();
	}

	return count;
}

static ssize_t aeon_fifofull_th_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	printk_fifofull_th_usage();

	return 0;
}

static ssize_t aeon_fifofull_th_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	unsigned short rx_th, tx_th;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 3) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "fifofull")) {
		if (cmdinfo.argc != 3)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_pkt_fifo_full_th(cmdinfo.args[0], cmdinfo.args[1], cmdinfo.args[2], phydev);
		pr_info("fifo full th write successfully\r\n");
	} else if (!strcmp(cmdinfo.cmd, "fifofull_get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_pkt_fifo_full_th_get(&rx_th, &tx_th, phydev);
		pr_info("fifo full th get rx_th %d, tx_th %d\r\n", rx_th, tx_th);
	} else {
		printk_fifofull_th_usage();
	}

	return count;
}

static ssize_t as22xxx_dbg_dump_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	as22xxx_printk_dbg_dump_usage();

	return 0;
}

static ssize_t as22xxx_dbg_dump_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	unsigned int recv_buf[IPC_DP_DUMP_NUM] = {0};
	unsigned short temp[CHAN_NUM * 2] = {0}, mode = 0, ii, chan_len[CHAN_NUM] = {0};
	unsigned short ldpc_err = 0, cfr_cnt = 0, cl37_an[2] = {0};
	unsigned int re_an_cnt = 0, snr[CHAN_NUM] = {0}, sds_link_down = 0;
	unsigned char sds_link[3] = {0}, eth_stat[3] = {0}, pcs_sel = 0, sds_spd, eth_spd;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "dbg_cnt_clr")) {
		aeon_ipc_sync_parity(phydev);
		aeon_clr_re_an_cnt(phydev);
		aeon_clr_cfr_cnt(phydev);
		aeon_ipc_cnt_clr(phydev);
		aeon_clr_sds_link_down_cnt(phydev);
	} else if (!strcmp(cmdinfo.cmd, "dbg_info")) {
		aeon_ipc_sync_parity(phydev);
		pr_info("\n");
		pr_info("====================ETH LINK REPORT====================\n");
		pr_info("ETH STATUS\n");
		pr_info("-------------------------------------------------------\n");
		aeon_get_eth_status(eth_stat, phydev);
		pr_info("%s %s %u\n", "Link Up", "............", (eth_stat[0] == 1));
		if (eth_stat[0] == 1) {
			eth_spd = eth_stat[1];
			if (eth_spd >= MDI_CFG_SPD_T10 && eth_spd <= MDI_CFG_SPD_T10G && ((eth_spd & (eth_spd - 1)) == 0)) {
				pr_info("%s %s %s\n", "Speed", "..............",
					ETH_SPEED[__builtin_ctz(eth_spd) - 1]);
			}
			pr_info("%s %s %u\n", "M/S", "................", eth_stat[2]);
			aeon_get_re_an_cnt(&re_an_cnt, phydev);
			pr_info("%s %s %u\n", "Re-AN Cnt", "..........", re_an_cnt);
			if (eth_spd > MDI_CFG_SPD_T1G) {
				aeon_get_ldpc_err(&ldpc_err, phydev);
				pr_info("%s %s %u\n", "Ldpc Error", ".........", ldpc_err);
				aeon_get_cfr_cnt(&cfr_cnt, phydev);
				pr_info("%s %s %u\n", "CFR Cnt", "............", cfr_cnt);
				aeon_ipc_cable_diag(IPC_CMD_CABLE_DIAG_CHAN_LEN,
							temp, mode, phydev);
				for (ii = 0; ii < CHAN_NUM / 2; ii++) {
					chan_len[ii * 2] = temp[ii] & 0xff;
					chan_len[ii * 2 + 1] = temp[ii] >> 8;
				}
				aeon_get_dp_snr(snr, phydev);
				pr_info("\nCHANNEL INFO\n");
				pr_info("-------------------------------------------------------\n");
				pr_info("CH  |   Length(m)   |   SNR(dB) * 65536\n");
				for (ii = 0; ii < CHAN_NUM; ii++)
					pr_info("%2d   |   %9d     |   %10u\n",
						ii, chan_len[ii], snr[ii]);
			}
		}
		pr_info("\n");
		pr_info("====================SDS LINK REPORT====================\n");
		pr_info("SDS STATUS\n");
		pr_info("-------------------------------------------------------\n");
		aeon_get_sds_link_status(sds_link, phydev);
		aeon_sds_pcs_get_cfg(&pcs_sel, &sds_spd, phydev);
		pr_info("%s %s %u\n", "Link Up", ".................", (sds_link[0] == 1));
		if (sds_link[1] <= 5)
			pr_info("%s %s %s\n", "Speed", "...................",
				SDS_SPEED[sds_link[1]]);
		pr_info("%s %s %u\n", "USXGMII Mode", "............", (pcs_sel == 1));
		aeon_get_sds_link_down_cnt(&sds_link_down, phydev);
		pr_info("%s %s %u\n", "Link Down Cnt", "...........", sds_link_down);
		aeon_get_cl37_an_stat(cl37_an, phydev);
		pr_info("\nCL37 AN STATUS\n");
		pr_info("-------------------------------------------------------\n");
		pr_info("%s %s %u\n", "Complete", "................", cl37_an[0]);
		pr_info("\n");
		aeon_ipc_cnt_dump(recv_buf, phydev);
		pr_info("=====================PKT CHK REPORT====================\n");
		pr_info("From SDS:\n");
		pr_info("  frm_cnt=%llu, crc_err=%llu, err_sym=%llu, runt=%d, oversize=%d\n",
			((u64)recv_buf[1] << 32) | recv_buf[0],
			((u64)recv_buf[3] << 32) | recv_buf[2],
			((u64)recv_buf[5] << 32) | recv_buf[4],
			recv_buf[6], recv_buf[7]);
		pr_info("To Eth:\n");
		pr_info("  frm_cnt=%llu, crc_err=%llu, err_sym=%llu, runt=%d, oversize=%d\n",
			((u64)recv_buf[9] << 32) | recv_buf[8],
			((u64)recv_buf[11] << 32) | recv_buf[10],
			((u64)recv_buf[13] << 32) | recv_buf[12],
			recv_buf[14], recv_buf[15]);
		pr_info("From Eth:\n");
		pr_info("  frm_cnt=%llu, crc_err=%llu, err_sym=%llu, runt=%d, oversize=%d\n",
			((u64)recv_buf[17] << 32) | recv_buf[16],
			((u64)recv_buf[19] << 32) | recv_buf[18],
			((u64)recv_buf[21] << 32) | recv_buf[20],
			recv_buf[22], recv_buf[23]);
		pr_info("To Sds:\n");
		pr_info("  frm_cnt=%llu, crc_err=%llu, err_sym=%llu, runt=%d, oversize=%d\n",
			((u64)recv_buf[25] << 32) | recv_buf[24],
			((u64)recv_buf[27] << 32) | recv_buf[26],
			((u64)recv_buf[29] << 32) | recv_buf[28],
			recv_buf[30], recv_buf[31]);
		pr_info("\nSDS RX ERR:\n");
		pr_info("-------------------------------------------------------\n");
		pr_info("%s %s %d\n", "Ber", ".................", recv_buf[32]);
		pr_info("%s %s %d\n", "Error BLK", "...........", recv_buf[33]);
		pr_info("=====================END OF REPORT=====================\n");
	} else {
		as22xxx_printk_dbg_dump_usage();
	}

	return count;
}

static ssize_t aeon_tm5_gain_idx_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_testmode5_gain_idx_usage();

	return 0;
}

static ssize_t aeon_tm5_gain_idx_write_proc(struct file *file, const char __user *buffer,
					    size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "gain")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_testmode5_gain_idx(cmdinfo.args[0], phydev);
		pr_info("Set testmode5 gain idx successfully\n");
	} else {
		printk_testmode5_gain_idx_usage();
	}

	return count;
}

static ssize_t aeon_clk_50M_input_sel_read_proc(struct file *file, char __user *buffer,
						size_t count, loff_t *pos)
{
	printk_clk_50M_input_sel_usage();
	return 0;
}

static ssize_t aeon_clk_50M_input_sel_write_proc(struct file *file, const char __user *buffer,
						 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	unsigned short val;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "clk_input")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		val = aeon_cl45_read(phydev, 0x2, 0x8000);
		switch (cmdinfo.args[0]) {
		case EXT_RFB:
			pr_info("XTAL using external RFB!\n");
			break;
		case INT_RFB:
			pr_info("XTAL using internal RFB!\n");
			break;
		case CMOS:
			pr_info("CMOS input!\n");
			break;
		default:
			pr_info("Useless input!\n");
			return -EINVAL;
		}
		val &= ~0x3;
		val |= (cmdinfo.args[0] & 0x3);
		aeon_cl45_write(phydev, 0x2, 0x8000, val);
	} else {
		printk_clk_50M_input_sel_usage();
	}

	return count;
}

static ssize_t aeon_power_mode_sel_read_proc(struct file *file, char __user *buffer,
					     size_t count, loff_t *pos)
{
	printk_power_mode_sel_usage();
	return 0;
}

static ssize_t aeon_power_mode_sel_write_proc(struct file *file, const char __user *buffer,
					      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "pwr_mode")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		if (cmdinfo.args[0] != POWER_DEFAULT_MODE &&
			cmdinfo.args[0] != POWER_SAVING_MODE) {
			pr_info("Useless input!\n");
			return -EINVAL;
		}
		aeon_ipc_sync_parity(phydev);
		aeon_set_pwr_mode(cmdinfo.args[0], phydev);
	} else {
		printk_power_mode_sel_usage();
	}

	return count;
}

static ssize_t aeon_set_sds_rx_losvth_read_proc(struct file *file, char __user *buffer,
						size_t count, loff_t *pos)
{
	printk_sds_rx_losvth_usage();
	return 0;
}

static ssize_t aeon_set_sds_rx_losvth_write_proc(struct file *file, const char __user *buffer,
						 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	ret = as22xxx_sds_rx_losvth_proc(val_string, &cmdinfo, phydev);
	if (ret < 0) {
		printk_sds_rx_losvth_usage();
		return ret;
	}

	return count;
}

static ssize_t aeon_set_sds_pol_rvt_read_proc(struct file *file, char __user *buffer,
					      size_t count, loff_t *pos)
{
	printk_sds_pol_rvt_usage();
	return 0;
}

static ssize_t aeon_set_sds_pol_rvt_write_proc(struct file *file, const char __user *buffer,
					       size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	ret = aeon_sds_pol_invert_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_sds_pol_rvt_usage();

	return count;
}

static ssize_t aeon_set_100bt_tm_adj_read_proc(struct file *file, char __user *buffer,
					      size_t count, loff_t *pos)
{
	printk_100bt_tm_adj_usage();
	return 0;
}

static ssize_t aeon_set_100bt_tm_adj_write_proc(struct file *file, const char __user *buffer,
					       size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct as2xxxx_priv *priv = phydev->priv;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	int input_val;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "adj")) {
		if (cmdinfo.argc != 1) {
			printk_100bt_tm_adj_usage();
			return -EINVAL;
		}

		input_val = (int)cmdinfo.args[0];

		if (input_val < -8 || input_val > 7) {
			printk_100bt_tm_adj_usage();
			return -ERANGE;
		}

		priv->tm_100bt_adj_add = input_val;
		pr_info("  Set 100bt tm adj successfully\n");
	} else {
		printk_100bt_tm_adj_usage();
	}

	return count;
}
/* as22xxx specific api end*/
static ssize_t aeon_set_geng_single_spd_read_proc(struct file *file, char __user *buf,
						  size_t size, loff_t *ppos)
{
	printk_set_geng_single_spd_usage();
	return 0;
}

static ssize_t aeon_set_geng_single_spd_write_proc(struct file *file, const char __user *buffer,
						   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	ret = aeon_set_geng_single_spd_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_set_geng_single_spd_usage();

	return count;
}

static ssize_t aeon_synce_enable_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_synce_enable_usage();
	return 0;
}

static ssize_t aeon_synce_enable_write_proc(struct file *file, const char __user *buffer,
					    size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	ret = aeon_synce_enable_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_synce_enable_usage();

	return count;
}

static ssize_t aeon_synce_mode_read_proc(struct file *file, char __user *buffer,
					 size_t count, loff_t *pos)
{
	printk_synce_mode_usage();
	return 0;
}

static ssize_t aeon_synce_mode_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	ret = aeon_synce_mode_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_synce_mode_usage();

	return count;
}

static ssize_t aeon_synce_output_clk_read_proc(struct file *file, char __user *buffer,
					       size_t count, loff_t *pos)
{
	printk_synce_output_clk_usage();
	return 0;
}

static ssize_t aeon_synce_output_clk_write_proc(struct file *file, const char __user *buffer,
						size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	ret = aeon_synce_output_clk_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_synce_output_clk_usage();

	return count;
}

static ssize_t aeon_10Base_Te_test_read_proc(struct file *file, char __user *buf,
					     size_t size, loff_t *ppos)
{
	printk_10Base_Te_test_usage();
	return 0;
}

static ssize_t aeon_10Base_Te_test_write_proc(struct file *file, const char __user *buffer,
					      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	ret = aeon_10Base_Te_test_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_10Base_Te_test_usage();

	return count;
}

static ssize_t aeon_set_stable_gphy_data_mode_read_proc(struct file *file, char __user *buf,
							size_t size, loff_t *ppos)
{
	printk_set_stable_gphy_data_mode_usage();
	return 0;
}

static ssize_t aeon_set_stable_gphy_data_mode_write_proc(struct file *file, const char __user *buffer,
							 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	ret = aeon_set_gphy_stable_data_mode_proc(val_string, &cmdinfo, phydev);
	if (ret < 0)
		printk_set_stable_gphy_data_mode_usage();

	return count;
}


static ssize_t aeon_read_reg_read_proc(struct file *file, char __user *buf,
				       size_t size, loff_t *ppos)
{
	printk_read_reg_usage();
	return 0;
}

static ssize_t aeon_read_reg_write_proc(struct file *file, const char __user *buffer,
					size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short value = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "ReadReg")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;

		value = aeon_cl45_read(phydev, cmdinfo.args[0], cmdinfo.args[1]);
		pr_info("Read register value: 0x%x\n", value);
	} else {
		printk_read_reg_usage();
	}

	return count;
}

static ssize_t aeon_write_reg_read_proc(struct file *file, char __user *buf,
					size_t size, loff_t *ppos)
{
	printk_write_reg_usage();
	return 0;
}

static ssize_t aeon_write_reg_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 3) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "WriteReg")) {
		if (cmdinfo.argc != 3)
			return -EINVAL;

		phy_write_mmd(phydev, cmdinfo.args[0], cmdinfo.args[1], cmdinfo.args[2]);
		pr_info("Write register successfully!\n");
	} else {
		printk_write_reg_usage();
	}

	return count;
}

static ssize_t aeon_eth_status_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_eth_status_usage();
	return 0;
}

static ssize_t aeon_eth_status_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short link_status, speed, value;
	unsigned char eth_stat[3] = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "ethstatus")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		value = aeon_cl45_read(phydev, 0x7, 0x8005);
		link_status = ((value & 0xF000) >> 12) == 9;
		pr_info("Link Status : %d\n", link_status);
		if (link_status) {
			value = aeon_cl45_read(phydev, 0x1E, 0x4002);
			speed = value & 0xFF;
			if (speed == 0x3)
				pr_info("Link up at 10G\n");
			else if (speed == 0x5)
				pr_info("Link up at 5G\n");
			else if (speed == 0x9)
				pr_info("Link up at 2.5G\n");
			else if (speed == 0x10)
				pr_info("Link up at 1G\n");
			else if (speed == 0x20)
				pr_info("Link up at 100M\n");
			else if (speed == 0x40)
				pr_info("Link up at 10M\n");

			aeon_ipc_sync_parity(phydev);
			aeon_get_eth_status(eth_stat, phydev);
			pr_info("%s %u\n", "M/S: ", eth_stat[2]);
		}
	} else {
		printk_eth_status_usage();
	}

	return count;
}

static ssize_t aeon_restart_an_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_restart_an_usage();
	return 0;
}

static ssize_t aeon_restart_an_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct as2xxxx_priv *priv = phydev->priv;
	struct an_mdi_cfg *priv_data = &priv->mdi_cfg;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short ms_related_cfg[4] = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "RestartAN")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		aeon_cu_an_get_ms_cfg(ms_related_cfg, phydev);
		if (priv_data->top_spd != 0xF)
			aeon_cu_an_set_top_spd(priv_data->top_spd, phydev);
		if (priv_data->eee_spd != 0xFF)
			aeon_cu_an_set_eee_spd(priv_data->eee_spd, phydev);
		if (priv_data->ms_en != 0xF) {
			ms_related_cfg[1] = priv_data->ms_en;
			aeon_cu_an_set_ms_cfg(ms_related_cfg[0],
					      ms_related_cfg[1], ms_related_cfg[2], phydev);
		}
		if (priv_data->ms_config != 0xF) {
			ms_related_cfg[2] = priv_data->ms_config;
			aeon_cu_an_set_ms_cfg(ms_related_cfg[0],
					      ms_related_cfg[1], ms_related_cfg[2], phydev);
		}
		if (priv_data->port_type != 0xF) {
			ms_related_cfg[0] = priv_data->port_type;
			aeon_cu_an_set_ms_cfg(ms_related_cfg[0],
					      ms_related_cfg[1], ms_related_cfg[2], phydev);
		}
		if (priv_data->smt_spd.enable != 0xF ||
		    priv_data->smt_spd.retry_limit != 0xF) {
			aeon_cu_an_enable_downshift(priv_data->smt_spd.enable,
						    priv_data->smt_spd.retry_limit, phydev);
		}
		if (priv_data->nstd_pbo != 0xFF)
			aeon_cu_an_enable_aeon_oui(priv_data->nstd_pbo, phydev);
		if (priv_data->trd_swap != 0xF ||
		    priv_data->trd_ovrd != 0xF)
			aeon_cu_an_set_trd_swap(priv_data->trd_ovrd, priv_data->trd_swap,
						phydev);
		if (priv_data->cfr != 0xF)
			aeon_cu_an_set_cfr(priv_data->cfr, phydev);
		aeon_ipc_sync_parity(phydev);
		aeon_cu_an_restart(phydev);
		pr_info("AN-related CFG finish, restart AN successfully!\n");
	} else {
		printk_restart_an_usage();
	}

	return count;
}

static ssize_t aeon_speed_mode_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	struct phy_device *phydev = file->private_data;

	printk_force_speed_usage(phydev);

	return 0;
}

static ssize_t aeon_speed_mode_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	struct phy_device *phydev = file->private_data;
	struct as2xxxx_priv *priv = phydev->priv;
	struct an_mdi_cfg *priv_data = &priv->mdi_cfg;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (cmdinfo.argc != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "10Gbps")) {
		priv_data->top_spd = MDI_CFG_SPD_T10G;
		pr_info("Set 10Gbps successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "5Gbps")) {
		priv_data->top_spd = MDI_CFG_SPD_T5G;
		pr_info("Set 5Gbps successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "2.5Gbps")) {
		priv_data->top_spd = MDI_CFG_SPD_T2P5G;
		pr_info("Set 2.5Gbps successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "1Gbps")) {
		priv_data->top_spd = MDI_CFG_SPD_T1G;
		pr_info("Set 1Gbps successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "100Mbps")) {
		priv_data->top_spd = MDI_CFG_SPD_T100;
		pr_info("Set 100Mbps successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "10Mbps")) {
		if (phy_is_as21xxx(phydev)) {
			printk_force_speed_usage(phydev);
		} else if (phy_is_as22xxx(phydev)) {
			priv_data->top_spd = MDI_CFG_SPD_T10;
			pr_info("Set 10Mbps successfully!\n");
		}
	} else {
		printk_force_speed_usage(phydev);
	}

	return count;
}

static ssize_t aeon_mdi_cfg_read_proc(struct file *file, char __user *buf,
				      size_t size, loff_t *ppos)
{
	printk_mdi_cfg_usage();
	return 0;
}

static ssize_t aeon_mdi_cfg_write_proc(struct file *file, const char __user *buffer,
				       size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct as2xxxx_priv *priv = phydev->priv;
	struct an_mdi_cfg *priv_data = &priv->mdi_cfg;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "FastRetrain")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;
		priv_data->fr_spd = cmdinfo.args[0];
		priv_data->thp_byp = cmdinfo.args[1];
		aeon_cu_an_set_fast_retrain(priv_data->fr_spd, priv_data->thp_byp, phydev);
		pr_info("CFG Fast Retrain successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "EEE")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		priv_data->eee_spd = cmdinfo.args[0];
		pr_info("CFG EEE successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "ManualMS")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		priv_data->ms_en = cmdinfo.args[0];
		pr_info("CFG Manual M/S enable successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "SetMS")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		priv_data->ms_config = cmdinfo.args[0];
		pr_info("CFG M/S successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "PortType")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		priv_data->port_type = cmdinfo.args[0];
		pr_info("CFG Port Type successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "Smartspd")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;
		priv_data->smt_spd.enable = cmdinfo.args[0];
		priv_data->smt_spd.retry_limit = cmdinfo.args[1];
		pr_info("CFG Smartspd successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "AeonOUI")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		priv_data->nstd_pbo = cmdinfo.args[0];
		pr_info("CFG aeon oui successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "TrdSwap")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;
		priv_data->trd_ovrd = cmdinfo.args[0];
		priv_data->trd_swap = cmdinfo.args[1];
		pr_info("CFG Trd Swap successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "CFR")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		priv_data->cfr = cmdinfo.args[0];
		pr_info("CFG CFR successfully!\n");
	} else {
		printk_mdi_cfg_usage();
	}

	return count;
}

static ssize_t aeon_sds_pcs_cfg_read_proc(struct file *file, char __user *buf,
					  size_t size, loff_t *ppos)
{
	printk_sds_pcs_cfg_usage();
	return 0;
}

static ssize_t aeon_sds_pcs_cfg_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char pcs_sel = 0, sds_spd = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "SdsPcs")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);

		aeon_sds_pcs_set_cfg(cmdinfo.args[0], cmdinfo.args[1], 0, phydev);

		pr_info("Set Sds Pcs successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "get")) {
		aeon_ipc_sync_parity(phydev);

		aeon_sds_pcs_get_cfg(&pcs_sel, &sds_spd, phydev);

		if (pcs_sel == 1) {
			if (sds_spd == 3)
				pr_info("USXGMII Mode!\n");
			else if (sds_spd == 0)
				pr_info("SGMII Mode!\n");
			else
				pr_info("Rate Adaptation Mode!\n");
		} else if (pcs_sel == 0)
			pr_info("XFI Mode!\n");

		if (sds_spd <= 5)
			pr_info("SDS Speed: %s\n", SDS_SPEED[sds_spd]);
	} else {
		printk_sds_pcs_cfg_usage();
	}

	return count;
}

static ssize_t aeon_phy_enable_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_phy_enable_usage();
	return 0;
}

static ssize_t aeon_phy_enable_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short sts = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "phyenable")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_phy_enable_mode(cmdinfo.args[0], phydev);
		pr_info("Set phy successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_get_phy_enable_mode(&sts, phydev);
		pr_info("phy enable : %u\n", sts);
	} else {
		printk_phy_enable_usage();
	}

	return count;
}

static ssize_t aeon_set_led_read_proc(struct file *file, char __user *buf, size_t size,
				      loff_t *ppos)
{
	printk_set_led_usage();
	return 0;
}

static ssize_t aeon_set_led_write_proc(struct file *file,
				       const char __user *buffer, size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 7) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "led")) {
		if (cmdinfo.argc != 7)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_set_led_cfg(cmdinfo.args[0], cmdinfo.args[1], cmdinfo.args[2],
				     cmdinfo.args[3], cmdinfo.args[4], cmdinfo.args[5],
				     cmdinfo.args[6], phydev);
		pr_info("Set LED successfully!\n");
	} else {
		printk_set_led_usage();
	}

	return count;
}

static ssize_t aeon_sds_pma_cfg_read_proc(struct file *file, char __user *buf,
					  size_t size, loff_t *ppos)
{
	printk_sds_pma_cfg_usage();
	return 0;
}

static ssize_t aeon_sds_pma_cfg_write_proc(struct file *file,
					   const char __user *buffer, size_t count,
					   loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 4) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "SdsPma")) {
		if (cmdinfo.argc != 4)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_sds_pma_set_cfg(cmdinfo.args[0], cmdinfo.args[1], cmdinfo.args[2],
				     cmdinfo.args[3], phydev);
		pr_info("Set Sds PMA successfully!\n");
	} else {
		printk_sds_pma_cfg_usage();
	}

	return count;
}

static ssize_t aeon_fw_version_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_get_fw_version_usage();
	return 0;
}

static ssize_t aeon_fw_version_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 }, version1[17] = { 0 };/* +1 for nul terminator */
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "ver")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_get_fw_version(version1, phydev);
		pr_info("Get FW version : %32s\n", version1);
	} else {
		printk_get_fw_version_usage();
	}

	return count;
}

static ssize_t aeon_temp_monitor_read_proc(struct file *file, char __user *buf,
					   size_t size, loff_t *ppos)
{
	printk_temp_monitor_usage();
	return 0;
}

static ssize_t aeon_temp_monitor_write_proc(struct file *file,
					    const char __user *buffer, size_t count,
					    loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short tempnow[16] = { 0 };
	s32 raw_temperature, temperature;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "temp")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_temp_monitor(cmdinfo.args[0], cmdinfo.args[1], tempnow, phydev);
		pr_info("Set temperature monitor successfully!\n");
		if (cmdinfo.args[0] == 0x4) {
			raw_temperature = (s32)((u32)tempnow[1] | ((u32)tempnow[2] << 16));
			temperature = raw_temperature >> 16;
			pr_info("Get temperature : %d celsius\n", temperature);
		}
	} else {
		printk_temp_monitor_usage();
	}

	return count;
}

static ssize_t aeon_sys_reboot_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_sys_reboot_usage();
	return 0;
}

static ssize_t aeon_sys_reboot_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "reboot")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_set_sys_reboot(phydev);
		pr_info("Reboot successfully!\n");
	} else {
		printk_sys_reboot_usage();
	}

	return count;
}

static ssize_t aeon_traffic_loopback_read_proc(struct file *file, char __user *buffer,
					       size_t count, loff_t *pos)
{
	printk_traffic_loopback_usage();

	return 0;
}

static ssize_t aeon_traffic_loopback_write_proc(struct file *file, const char __user *buffer,
						size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char pcs_sel = 0, sds_spd = 0;
	int ret = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (phy_is_as21xxx(phydev)) {
		if (!strcmp(cmdinfo.cmd, "sds")) {
			aeon_ipc_enable_sds_loopback(phydev);
			pr_info("  Set sds loopback successfully\n");
		} else if (!strcmp(cmdinfo.cmd, "eth")) {
			aeon_ipc_sync_parity(phydev);
			aeon_sds_pcs_get_cfg(&pcs_sel, &sds_spd, phydev);
			aeon_ipc_sync_parity(phydev);
			aeon_sds_pcs_set_cfg(pcs_sel, sds_spd, 3, phydev);
			pr_info("  Set eth loopback successfully\n");
		} else {
			printk_traffic_loopback_usage();
		}
	} else if (phy_is_as22xxx(phydev)) {
		ret = aeon_set_rmt_lpbk_proc(val_string, &cmdinfo, phydev);
		if (ret < 0)
			printk_traffic_loopback_usage();
	}

	return count;
}

#ifdef DUAL_FLASH
static ssize_t aeon_burn_flash_read_proc(struct file *file, char __user *buf,
					 size_t size, loff_t *ppos)
{
	printk_sys_dual_flash();
	return 0;
}

static ssize_t aeon_burn_flash_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "flash")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_burn_image(cmdinfo.args[0], phydev);
		pr_info("Set flash_burning successfully!\n");
	} else {
		printk_sys_dual_flash();
	}

	return count;
}

static ssize_t aeon_erase_flash_read_proc(struct file *file, char __user *buf,
					  size_t size, loff_t *ppos)
{
	printk_erase_flash();
	return 0;
}

static ssize_t aeon_erase_flash_write_proc(struct file *file,
					   const char __user *buffer, size_t count,
					   loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	long flash_addr;
	long erase_size;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "erase")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;

		flash_addr = cmdinfo.args[0];
		erase_size = cmdinfo.args[1];
		if (flash_addr < 0 || erase_size <= 0 ||
		    flash_addr >= FLASH_CHIP_SIZE ||
		    erase_size > FLASH_CHIP_SIZE - flash_addr)
			return -ERANGE;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_erase_flash((unsigned int)flash_addr, (unsigned int)erase_size, 2, phydev);
		pr_info("Erase flash successfully!\n");
	} else {
		printk_erase_flash();
	}

	return count;
}
#endif

static ssize_t aeon_test_mode_read_proc(struct file *file, char __user *buf,
					size_t size, loff_t *ppos)
{
	printk_test_mode_usage();
	return 0;
}

static ssize_t aeon_test_mode_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct as2xxxx_priv *priv = phydev->priv;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short input1 = 0;
	unsigned short tone = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 3) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "100mtest")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_100m_test_mode(phydev);
		if (priv->tm_100bt_adj_add != 0) {
			aeon_ipc_sync_parity(phydev);
			aeon_100bt_tm_adj(priv->tm_100bt_adj_add, phydev);
		}
		pr_info("Set 100M test mode successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "1gtest")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_1g_test_mode(cmdinfo.args[0], phydev);
		pr_info("Set 1G test mode successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "ngtest")) {
		if (cmdinfo.argc < 2 || cmdinfo.argc > 3) {
			pr_info("Wrong number of arguments for ngtest!\n");
			printk_test_mode_usage();
			return -EINVAL;
		}

		/* check speed selector: only 1/2/3 allowed */
		if (cmdinfo.args[0] < 1 || cmdinfo.args[0] > 3) {
			pr_info("ngtest invalid speed arg %ld\n", cmdinfo.args[0]);
			printk_test_mode_usage();
			return -ERANGE;
		}

		if (cmdinfo.args[0] == 1)
			input1 = MDI_CFG_SPD_T2P5G;
		else if (cmdinfo.args[0] == 2)
			input1 = MDI_CFG_SPD_T5G;
		else if (cmdinfo.args[0] == 3)
			input1 = MDI_CFG_SPD_T10G;
		if (cmdinfo.args[1] == 4 && cmdinfo.argc == 2) {
			pr_info("Please input test tone!\n");
			printk_test_mode_usage();
			return -EINVAL;
		}
		if (cmdinfo.argc == 3) {
			if (cmdinfo.args[1] != 4) {
				pr_info("Test tone is useless here!\n");
				printk_test_mode_usage();
				return -EINVAL;
			}
			tone = cmdinfo.args[2];
		}
		aeon_ipc_sync_parity(phydev);
		aeon_ng_test_mode(input1, cmdinfo.args[1], tone, phydev);
		pr_info("Set NG test mode successfully!\n");
	} else {
		printk_test_mode_usage();
	}

	return count;
}

static ssize_t aeon_tx_fullscale_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_tx_fullscale_usage();
	return 0;
}

static ssize_t aeon_tx_fullscale_write_proc(struct file *file,
					    const char __user *buffer, size_t count,
					    loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short short_delta[4] = { 0 }, speed_all[5] = {4, 8, 16, 32, 64}, i = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 5) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "txfullscale")) {
		if (cmdinfo.argc != 5)
			return -EINVAL;

		for (i = 0; i < 4; i++)
			short_delta[i] = (unsigned short)(cmdinfo.args[i + 1] + 32678);
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_set_tx_fullscale_delta(cmdinfo.args[0], short_delta, phydev);
		pr_info("Set TX full scale successfully!\n");
	} else if (!strcmp(cmdinfo.cmd, "get")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		for (i = 0; i < 5; i++) {
			aeon_ipc_sync_parity(phydev);
			aeon_ipc_get_tx_fullscale_delta(speed_all[i], short_delta, phydev);
			pr_info("speed : %u, tx_fullscale : %d %d %d %d\n", speed_all[i],
				(short)short_delta[0], (short)short_delta[1],
				(short)short_delta[2], (short)short_delta[3]);
		}
		pr_info("Get TX full scale successfully!\n");
	} else {
		printk_tx_fullscale_usage();
	}

	return count;
}

static ssize_t aeon_wol_ctrl_read_proc(struct file *file, char __user *buffer,
				       size_t count, loff_t *pos)
{
	printk_wol_ctrl_usage();
	return 0;
}

static ssize_t aeon_wol_ctrl_write_proc(struct file *file, const char __user *buffer,
					size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short short_delta[3] = { 0 }, i = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 4) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "wolctrl")) {
		if (cmdinfo.argc != 4)
			return -EINVAL;

		for (i = 0; i < 3; i++)
			short_delta[i] = (unsigned short)cmdinfo.args[i + 1];
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_set_wol(cmdinfo.args[0], short_delta, phydev);
		pr_info("Set wol successfully!\n");
	} else {
		printk_wol_ctrl_usage();
	}

	return count;
}

static ssize_t aeon_smi_command_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	printk_smi_ctrl_usage();
	return 0;
}

static ssize_t aeon_smi_command_write_proc(struct file *file,
					   const char __user *buffer, size_t count,
					   loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short short_delta[3] = { 0 }, i = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 2) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "smicommand")) {
		if (cmdinfo.argc != 2)
			return -EINVAL;

		for (i = 0; i < 2; i++)
			short_delta[i] = (unsigned short)cmdinfo.args[i];
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_smi_command(short_delta, phydev);
		pr_info("Set SMI Command successfully!\n");
	} else {
		printk_smi_ctrl_usage();
	}

	return count;
}

static ssize_t aeon_set_irq_en_read_proc(struct file *file, char __user *buffer,
					 size_t count, loff_t *pos)
{
	printk_set_irq_en_usage();
	return 0;
}

static ssize_t aeon_set_irq_en_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short short_delta[6] = { 0 }, i = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 4) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "setirqen")) {
		if (cmdinfo.argc != 4)
			return -EINVAL;

		for (i = 0; i < 4; i++)
			short_delta[i] = (unsigned short)cmdinfo.args[i];
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_irq_en(short_delta, phydev);
		pr_info("Set irq en successfully!\n");
	} else {
		printk_set_irq_en_usage();
	}

	return count;
}

static ssize_t aeon_set_irq_clr_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	printk_set_irq_clr_usage();
	return 0;
}

static ssize_t aeon_set_irq_clr_write_proc(struct file *file,
					   const char __user *buffer, size_t count,
					   loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "setirqclr")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_irq_clr(cmdinfo.args[0], phydev);
		pr_info("Set irq clr successfully!\n");
	} else {
		printk_set_irq_clr_usage();
	}

	return count;
}

static ssize_t aeon_query_irq_read_proc(struct file *file, char __user *buffer,
					size_t count, loff_t *pos)
{
	printk_query_irq_status_usage();

	return 0;
}

static ssize_t aeon_query_irq_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short param = 0;
	struct irq_stats stats;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 0) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "queryirq")) {
		if (cmdinfo.argc != 0)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_ipc_irq_query(&param, phydev);
		pr_info("query irq status is 0x%x!\n", param);
		*(unsigned char *)&stats = (unsigned char)param;
		pr_info("wol_sts: %u, link_sts: %u\n", stats.wol_sts, stats.link_sts);
	} else {
		printk_query_irq_status_usage();
	}

	return count;
}

static ssize_t aeon_cable_diag_read_proc(struct file *file, char __user *buffer,
					 size_t count, loff_t *pos)
{
	printk_cable_diag_usage();
	return 0;
}

static ssize_t aeon_cable_diag_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short ii = 0, temp[8] = { 0 }, mode = 0;
	int output = 0;
	unsigned short ipc_cmd_cable_diag_get = 0, ipc_cmd_cable_diag_set = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (cmdinfo.argc > 1)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "chanlen")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_cable_diag(IPC_CMD_CABLE_DIAG_CHAN_LEN, temp, mode, phydev);
		pr_info("channel length(m) : ");
		for (ii = 0; ii < CHAN_NUM / 2; ii++)
			pr_info("%u  %u  ", temp[ii] & 0xff, (temp[ii] >> 8));
		pr_info("\n");
	} else if (!strcmp(cmdinfo.cmd, "ppmofst")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_cable_diag(IPC_CMD_CABLE_DIAG_PPM_OFST, temp, mode, phydev);
		output = temp[0] | (temp[1] << 16);
		pr_info("frequency offset : %d\n", output);
	} else if (!strcmp(cmdinfo.cmd, "snrmargin")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_cable_diag(IPC_CMD_CABLE_DIAG_SNR_MARG, temp, mode, phydev);
		pr_info("SNR margin : ");
		for (ii = 0; ii < 2 * CHAN_NUM; ii++) {
			output = temp[ii];
			++ii;
			output |= (temp[ii] << 16);
			pr_info("%d  ", output);
		}
		pr_info("\n");
	} else if (!strcmp(cmdinfo.cmd, "chanskew")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_cable_diag(IPC_CMD_CABLE_DIAG_CHAN_SKW, temp, mode, phydev);
		pr_info("channel skew : ");
		for (ii = 0; ii < 2 * CHAN_NUM; ii++) {
			output = temp[ii];
			++ii;
			output |= (temp[ii] << 16);
			pr_info("%d  ", output);
		}
		pr_info("\n");
	} else if (!strcmp(cmdinfo.cmd, "set")) {
		mode = cmdinfo.args[0];
		aeon_ipc_sync_parity(phydev);

		if (phy_is_as21xxx(phydev))
			ipc_cmd_cable_diag_set = IPC_CMD_CABLE_DIAG_SET_AS21XXX;
		else if (phy_is_as22xxx(phydev))
			ipc_cmd_cable_diag_set = IPC_CMD_CABLE_DIAG_SET_AS22XXX;
		else
			return -ENODEV;

		aeon_ipc_cable_diag(ipc_cmd_cable_diag_set, temp, mode, phydev);
	} else if (!strcmp(cmdinfo.cmd, "get")) {
		aeon_ipc_sync_parity(phydev);

		if (phy_is_as21xxx(phydev))
			ipc_cmd_cable_diag_get = IPC_CMD_CABLE_DIAG_GET_AS21XXX;
		else if (phy_is_as22xxx(phydev))
			ipc_cmd_cable_diag_get = IPC_CMD_CABLE_DIAG_GET_AS22XXX;
		else
			return -ENODEV;

		aeon_ipc_cable_diag(ipc_cmd_cable_diag_get, temp, mode, phydev);
		pr_info("channel length(m) : ");
		for (ii = 0; ii < CHAN_NUM / 2; ii++)
			pr_info("%u  %u  ", temp[ii] & 0xff, (temp[ii] >> 8));
		pr_info("\nimp_type : ");
		for (ii = 0; ii < CHAN_NUM / 2; ii++)
			pr_info("%s  %s  ", IMP_TYPE_STR[temp[ii + CHAN_NUM / 2] & 0x03],
				IMP_TYPE_STR[(temp[ii + CHAN_NUM / 2] >> 8) & 0x03]);
		pr_info("\nres_conf : ");
		pr_info("0x%x\n", temp[CHAN_NUM] & 0xff);
	} else {
		printk_cable_diag_usage();
	}

	return count;
}

static ssize_t aeon_eye_diagram_read_proc(struct file *file, char __user *buffer,
					  size_t count, loff_t *pos)
{
	printk_sds_eye_diagram_usage();
	return 0;
}

static ssize_t aeon_eye_diagram_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 }, buf[PRINT_CHUNK] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };
	unsigned short ii, grp, offset = 0;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "eyescan")) {
		for (grp = 0; grp < EYE_GRPS ; ++grp) {
			aeon_ipc_sync_parity(phydev);
			aeon_ipc_eye_scan(0, grp, &raw_eye_data[grp * EYE_STRIDE], phydev);
			msleep(1000);
			aeon_ipc_sync_parity(phydev);
			aeon_ipc_eye_scan(0, grp, &raw_eye_data[grp * EYE_STRIDE], phydev);
		}
	} else if (!strcmp(cmdinfo.cmd, "eyeshow")) {
		msleep(20);
		for (ii = 0; ii < EYE_TOTAL_BYTES; ii++) {
			if ((ii + 1) % 16 == 0) {
				pr_info("%s\n", buf);
				offset = 0;
				memset(buf, 0, sizeof(buf));
			}
			offset += snprintf(buf + offset, sizeof(buf) - offset,
					   "0x%04x ", raw_eye_data[ii]);
		}
		if (offset > 0)
			pr_info("%s\n", buf);
		else
			pr_info("\n");

		memset(raw_eye_data, 0, EYE_TOTAL_BYTES * sizeof(unsigned short));
	} else {
		printk_sds_eye_diagram_usage();
	}

	return count;
}

static ssize_t aeon_force_mode_read_proc(struct file *file, char __user *buffer,
					 size_t count, loff_t *pos)
{
	printk_force_mode_usage();

	return 0;
}

static ssize_t aeon_force_mode_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "force100M")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_set_man_duplex(cmdinfo.args[0], phydev);
		/* switch speed */
		aeon_cu_an_set_top_spd(MDI_CFG_SPD_T100, phydev);
		/* enable AN */
		aeon_cu_an_enable(0, phydev);
		pr_info("Force 100M successfully!\n");
	} else {
		printk_force_mode_usage();
	}

	return count;
}

static ssize_t aeon_parallel_det_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_parallel_det_usage();
	return 0;
}

static ssize_t aeon_parallel_det_write_proc(struct file *file, const char __user *buffer,
					    size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "paradet")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_parallel_det(cmdinfo.args[0], phydev);
		pr_info("Set parallel detection successfully!\n");
	} else {
		printk_parallel_det_usage();
	}

	return count;
}

static ssize_t aeon_force_mdi_mode_read_proc(struct file *file, char __user *buffer,
					     size_t count, loff_t *pos)
{
	printk_force_mdi_mode_usage();

	return 0;
}

static ssize_t aeon_force_mdi_mode_write_proc(struct file *file, const char __user *buffer,
					      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "mdi")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		if (cmdinfo.args[0] == 1)
			aeon_set_man_mdi(phydev);
		else if (cmdinfo.args[0] == 0)
			aeon_set_man_mdix(phydev);
		else
			return -EINVAL;

		pr_info("Force mdi/mdix mode successfully!\n");
	} else {
		printk_force_mdi_mode_usage();
	}

	return count;
}

static ssize_t aeon_read_log_read_proc(struct file *file, char __user *buffer,
				       size_t count, loff_t *pos)
{
	printk_phylog_usage();

	return 0;
}

static ssize_t aeon_read_log_write_proc(struct file *file, const char __user *buffer,
					size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	unsigned short log_size = 0, buf_size = 0;
	char *log_raw = NULL;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};
	unsigned int wptr = 0, i = 0, start = 0, print_len = 0;
	int ret;

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "readlog")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_log_size(&log_size, phydev);
		pr_info("AEON console log, available: %u bytes\n", log_size);

		log_raw = kcalloc(log_size + 1, 1, GFP_KERNEL);
		if (!log_raw)
			return -EINVAL;

		while (log_size > wptr) {
			buf_size = log_size - wptr;
			if (buf_size > IPC_PAYLOAD_SIZE)
				buf_size = IPC_PAYLOAD_SIZE;

			ret = aeon_ipc_read_log(buf_size, (u16)wptr, log_raw, phydev);
			if (ret) {
				kfree(log_raw);
				return ret;
			}
			wptr += buf_size;
		}

		log_raw[log_size] = '\0';

		start = 0;
		for (i = 0; i < (log_size + 1); i++) {
			if (log_raw[i] == '\r' || log_raw[i] == '\n' || log_raw[i] == '\0') {
				print_len = (i > start) ? (i - start) : 0;
				if (print_len)
					pr_info("%.*s\n", print_len, log_raw + start);
				start = i + 1;
			}
		}
		pr_info("\n");

		pr_info("aeon_read_log_end\r\n");

		kfree(log_raw);
	} else if (!strcmp(cmdinfo.cmd, "cleanlog")) {
		aeon_ipc_sync_parity(phydev);
		aeon_ipc_log_clean(phydev);
		pr_info("clean aeon log successfully\r\n");
	} else {
		printk_phylog_usage();
	}

	return count;
}

static ssize_t aeon_enable_an_read_proc(struct file *file, char __user *buffer,
					size_t count, loff_t *pos)
{
	printk_enable_an_usage();

	return 0;
}

static ssize_t aeon_enable_an_write_proc(struct file *file, const char __user *buffer,
					 size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = {0};
	struct parsed_cmd cmdinfo = {0};

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "enableAN")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;

		aeon_ipc_sync_parity(phydev);
		aeon_cu_an_enable(cmdinfo.args[0], phydev);
		pr_info("Enable/Disable AN successfully!\n");
	} else {
		printk_enable_an_usage();
	}

	return count;
}

static ssize_t aeon_sds_restart_read_proc(struct file *file, char __user *buffer,
					   size_t count, loff_t *pos)
{
	printk_sds_restart_usage();

	return 0;
}

static ssize_t aeon_sds_restart_write_proc(struct file *file, const char __user *buffer,
					   size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	char val_string[MAX_BUF] = { 0 };
	struct parsed_cmd cmdinfo = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	if (parse_cmd_args(val_string, &cmdinfo, 1) != 0)
		return -EINVAL;

	if (!strcmp(cmdinfo.cmd, "sds")) {
		if (cmdinfo.argc != 1)
			return -EINVAL;
		aeon_sds_restart(cmdinfo.args[0], phydev);
		pr_info("  Set sds restart successfully\n");
	} else {
		printk_sds_restart_usage();
	}

	return count;
}

/*
 * Copy a debugfs write from user space and split it into cmd + args.
 * Return 0 on success or a negative errno.
 */
static int aeon_ptp_parse_user_cmd(const char __user *buffer, size_t count,
				   struct parsed_cmd *cmdinfo, int max_args)
{
	char val_string[MAX_BUF] = { 0 };

	if (count >= sizeof(val_string))
		return -EINVAL;

	if (copy_from_user(val_string, buffer, count))
		return -EFAULT;

	val_string[count] = '\0';

	return parse_cmd_args(val_string, cmdinfo, max_args);
}

/*
 * Poll an FSM status getter until it reports @target or @retries polls elapse.
 * @last_sts receives the last status read. Return 0 or -ETIMEDOUT.
 */
static int aeon_wait_fsm_sts(struct phy_device *phydev,
			     unsigned short (*get_sts)(struct phy_device *),
			     unsigned short target, unsigned int retries,
			     unsigned short *last_sts)
{
	unsigned int i;

	for (i = 0; i < retries; i++) {
		*last_sts = get_sts(phydev);
		if (*last_sts == target)
			return 0;
		msleep(TRACKING_POLL_INTERVAL_MS);
	}

	return -ETIMEDOUT;
}

static int aeon_ptp_set_enable(struct phy_device *phydev, bool enable)
{
	const char *action = enable ? "Enable" : "Disable";
	unsigned short sts = 0;
	int ret;

	aeon_ptp_enable(enable, phydev);
	ret = aeon_wait_fsm_sts(phydev, aeon_ptp_fsm_sts,
				enable ? PTP_FSM_STS_RUNNING : PTP_FSM_STS_IDLE,
				TRACKING_WAITING_FOUR_SECOND, &sts);
	if (ret)
		pr_info("  %s ptp fail, sts %u\n", action, sts);
	else
		pr_info("  %s ptp successful\n", action);

	return ret;
}

static int aeon_synce_set_enable(struct phy_device *phydev, bool enable)
{
	const char *action = enable ? "Enable" : "Disable";
	unsigned short sts = 0;
	int ret;

	/* stop synce first, reconfigure mode and restart it when enabling */
	aeon_synce_enable_cfg(enable, 0, phydev);
	if (enable) {
		aeon_synce_mode_cfg(2, phydev);
		aeon_synce_enable_cfg(1, 1, phydev);
	}

	ret = aeon_wait_fsm_sts(phydev, aeon_synce_fsm_sts,
				enable ? SYNCE_FSM_STS_LOCKED : SYNCE_FSM_STS_IDLE,
				TRACKING_WAITING_ONE_MINUTE, &sts);
	if (ret)
		pr_info("  %s synce fail, sts %u\n", action, sts);
	else
		pr_info("  %s synce successful\n", action);

	return ret;
}

static inline bool aeon_arg_is_bool(long val)
{
	return val == 0 || val == 1;
}

static ssize_t aeon_ptp_enable_read_proc(struct file *file, char __user *buffer,
					 size_t count, loff_t *pos)
{
	printk_ptp_enable_usage();
	return 0;
}

static ssize_t aeon_ptp_enable_write_proc(struct file *file, const char __user *buffer,
					  size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct parsed_cmd cmdinfo = { 0 };
	int ret;

	ret = aeon_ptp_parse_user_cmd(buffer, count, &cmdinfo, 1);
	if (ret)
		return ret;

	if (strcmp(cmdinfo.cmd, "ptp")) {
		printk_ptp_enable_usage();
		return count;
	}

	if (cmdinfo.argc != 1 || !aeon_arg_is_bool(cmdinfo.args[0])) {
		printk_ptp_enable_usage();
		return -EINVAL;
	}

	aeon_ipc_sync_parity(phydev);
	aeon_ptp_set_enable(phydev, cmdinfo.args[0]);

	return count;
}

static ssize_t aeon_ptp_ms_read_proc(struct file *file, char __user *buffer,
				     size_t count, loff_t *pos)
{
	printk_ptp_ms_usage();
	return 0;
}

static ssize_t aeon_ptp_ms_write_proc(struct file *file, const char __user *buffer,
				      size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct parsed_cmd cmdinfo = { 0 };
	int ret;

	ret = aeon_ptp_parse_user_cmd(buffer, count, &cmdinfo, 1);
	if (ret)
		return ret;

	if (strcmp(cmdinfo.cmd, "ptp")) {
		printk_ptp_ms_usage();
		return count;
	}

	if (cmdinfo.argc != 1 || !aeon_arg_is_bool(cmdinfo.args[0])) {
		printk_ptp_ms_usage();
		return -EINVAL;
	}

	aeon_ipc_sync_parity(phydev);
	aeon_ptp_ms(cmdinfo.args[0], phydev);
	pr_info("  Set ms cfg successful\n");

	return count;
}

static ssize_t aeon_ptp_simplified_enable_read_proc(struct file *file, char __user *buffer,
						    size_t count, loff_t *pos)
{
	printk_ptp_simplified_usage();
	return 0;
}

static ssize_t aeon_ptp_simplified_enable_write_proc(struct file *file, const char __user *buffer,
						     size_t count, loff_t *pos)
{
	struct phy_device *phydev = file->private_data;
	struct parsed_cmd cmdinfo = { 0 };
	unsigned char eth_stat[3] = { 0 };
	unsigned char link_ms, ptp_ms;
	bool ptp_en, synce_en;
	int ret;

	ret = aeon_ptp_parse_user_cmd(buffer, count, &cmdinfo, 2);
	if (ret)
		return ret;

	if (strcmp(cmdinfo.cmd, "ptp")) {
		printk_ptp_simplified_usage();
		return count;
	}

	if (cmdinfo.argc != 2 || !aeon_arg_is_bool(cmdinfo.args[0]) ||
	    !aeon_arg_is_bool(cmdinfo.args[1])) {
		printk_ptp_simplified_usage();
		return -EINVAL;
	}

	ptp_en = cmdinfo.args[0];
	synce_en = cmdinfo.args[1];

	aeon_ipc_sync_parity(phydev);
	aeon_get_eth_status(eth_stat, phydev);
	link_ms = eth_stat[2];
	if (link_ms > 1) {
		pr_info("  Unknown link M/S status %u\n", link_ms);
		return -EIO;
	}

	/* ptp follows link M/S when enabled, and is left in mode 1 when disabled */
	ptp_ms = ptp_en ? link_ms : 1;
	aeon_ptp_ms(ptp_ms, phydev);
	aeon_ptp_set_enable(phydev, ptp_en);

	/* synce only applies when link M/S status is 0 */
	if (link_ms == 0)
		aeon_synce_set_enable(phydev, synce_en);

	return count;
}

/******************************************************************************
 * Register debugfs Read/Write Func
 *****************************************************************************/
/* as21xxx specific api start*/
static const struct file_operations aeon_mdc_timing_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_mdc_timing_read_proc,
	.write = aeon_mdc_timing_write_proc,
};

static const struct file_operations aeon_auto_eee_cfg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_auto_eee_cfg_read_proc,
	.write = aeon_auto_eee_cfg_write_proc,
};

static const struct file_operations aeon_pkt_chk_cfg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_pkt_chk_cfg_read_proc,
	.write = aeon_pkt_chk_cfg_write_proc,
};

static const struct file_operations aeon_sds_wait_eth_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_wait_eth_cfg_read_proc,
	.write = aeon_sds_wait_eth_cfg_write_proc,
};

static const struct file_operations aeon_sds_restart_an_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_restart_an_read_proc,
	.write = aeon_sds_restart_an_write_proc,
};

static const struct file_operations aeon_tx_power_lvl = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_tx_power_lvl_read_proc,
	.write = aeon_tx_power_lvl_write_proc,
};

static const struct file_operations aeon_sds2nd_enable_cfg = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds2nd_enable_read_proc,
	.write = aeon_sds2nd_enable_write_proc,
};

static const struct file_operations aeon_sds2nd_eq = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds2nd_eq_read_proc,
	.write = aeon_sds2nd_eq_write_proc,
};

static const struct file_operations aeon_sds2nd_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds2nd_mode_read_proc,
	.write = aeon_sds2nd_mode_write_proc,
};

static const struct file_operations aeon_sds2nd_eye_diagram_data = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds2nd_eye_diagram_read_proc,
	.write = aeon_sds2nd_eye_diagram_write_proc,
};

static const struct file_operations aeon_normal_retrain = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_normal_retrain_read_proc,
	.write = aeon_normal_retrain_write_proc,
};

static const struct file_operations aeon_auto_link = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_auto_link_read_proc,
	.write = aeon_auto_link_write_proc,
};

static const struct file_operations aeon_sds_txfir = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_txfir_read_proc,
	.write = aeon_sds_txfir_write_proc,
};

static const struct file_operations aeon_ra_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_ra_mode_read_proc,
	.write = aeon_ra_mode_write_proc,
};
/* as21xxx specific api end*/

/* as22xxx specific api start*/
static const struct file_operations aeon_dpc_fc = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_dpc_fc_read_proc,
	.write = aeon_dpc_fc_write_proc,
};

static const struct file_operations aeon_dpc_eee = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_dpc_eee_mode_read_proc,
	.write = aeon_dpc_eee_mode_write_proc,
};

static const struct file_operations aeon_dpc_buffer = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_dpc_buffer_mode_read_proc,
	.write = aeon_dpc_buffer_mode_write_proc,
};

static const struct file_operations aeon_eee_clk_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_eee_clk_read_proc,
	.write = aeon_eee_clk_write_proc,
};

static const struct file_operations aeon_sds_eq_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_eq_read_proc,
	.write = aeon_sds_eq_write_proc,
};

static const struct file_operations aeon_i2c_enable = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_i2c_enable_read_proc,
	.write = aeon_i2c_enable_write_proc,
};

static const struct file_operations aeon_fifofull_th = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_fifofull_th_read_proc,
	.write = aeon_fifofull_th_write_proc,
};

static const struct file_operations aeon_tm5_gain = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_tm5_gain_idx_read_proc,
	.write = aeon_tm5_gain_idx_write_proc,
};

static const struct file_operations aeon_clk_50M_input_sel = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_clk_50M_input_sel_read_proc,
	.write = aeon_clk_50M_input_sel_write_proc,
};

static const struct file_operations aeon_power_mode_sel = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_power_mode_sel_read_proc,
	.write = aeon_power_mode_sel_write_proc,
};

static const struct file_operations aeon_set_sds_rx_losvth = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_sds_rx_losvth_read_proc,
	.write = aeon_set_sds_rx_losvth_write_proc,
};

static const struct file_operations aeon_set_sds_pol_rvt = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_sds_pol_rvt_read_proc,
	.write = aeon_set_sds_pol_rvt_write_proc,
};

static const struct file_operations aeon_set_100bt_tm_adj = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_100bt_tm_adj_read_proc,
	.write = aeon_set_100bt_tm_adj_write_proc,
};
/* as22xxx specific api end*/

static const struct file_operations aeon_set_geng_single_spd = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_geng_single_spd_read_proc,
	.write = aeon_set_geng_single_spd_write_proc,
};

static const struct file_operations aeon_synce_enable = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_synce_enable_read_proc,
	.write = aeon_synce_enable_write_proc,
};

static const struct file_operations aeon_synce_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_synce_mode_read_proc,
	.write = aeon_synce_mode_write_proc,
};

static const struct file_operations aeon_synce_output_clk = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_synce_output_clk_read_proc,
	.write = aeon_synce_output_clk_write_proc,
};

static const struct file_operations aeon_10BaseT_test = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_10Base_Te_test_read_proc,
	.write = aeon_10Base_Te_test_write_proc,
};

static const struct file_operations aeon_set_stable_gphy_data_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_stable_gphy_data_mode_read_proc,
	.write = aeon_set_stable_gphy_data_mode_write_proc,
};

#ifdef DUAL_FLASH
static const struct file_operations aeon_burn_flash_image_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_burn_flash_read_proc,
	.write = aeon_burn_flash_write_proc,
};

static const struct file_operations aeon_erase_flash_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_erase_flash_read_proc,
	.write = aeon_erase_flash_write_proc,
};
#endif

static const struct file_operations aeon_traffic_loopback = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_traffic_loopback_read_proc,
	.write = aeon_traffic_loopback_write_proc,
};

static const struct file_operations aeon_set_speed_mode_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_speed_mode_read_proc,
	.write = aeon_speed_mode_write_proc,
};

static const struct file_operations aeon_set_mdi_cfg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_mdi_cfg_read_proc,
	.write = aeon_mdi_cfg_write_proc,
};

static const struct file_operations aeon_set_sds_pcs_cfg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_pcs_cfg_read_proc,
	.write = aeon_sds_pcs_cfg_write_proc,
};

static const struct file_operations aeon_set_sds_pma_cfg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_pma_cfg_read_proc,
	.write = aeon_sds_pma_cfg_write_proc,
};

static const struct file_operations aeon_fw_version_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_fw_version_read_proc,
	.write = aeon_fw_version_write_proc,
};

static const struct file_operations aeon_restart_an_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_restart_an_read_proc,
	.write = aeon_restart_an_write_proc,
};

static const struct file_operations aeon_set_led_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_led_read_proc,
	.write = aeon_set_led_write_proc,
};

static const struct file_operations aeon_temp_monitor_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_temp_monitor_read_proc,
	.write = aeon_temp_monitor_write_proc,
};

static const struct file_operations aeon_set_sys_reboot_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sys_reboot_read_proc,
	.write = aeon_sys_reboot_write_proc,
};

static const struct file_operations aeon_read_reg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_read_reg_read_proc,
	.write = aeon_read_reg_write_proc,
};

static const struct file_operations aeon_write_reg_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_write_reg_read_proc,
	.write = aeon_write_reg_write_proc,
};

static const struct file_operations aeon_get_eth_status_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_eth_status_read_proc,
	.write = aeon_eth_status_write_proc,
};

static const struct file_operations aeon_phy_enable_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_phy_enable_read_proc,
	.write = aeon_phy_enable_write_proc,
};

static const struct file_operations aeon_test_mode_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_test_mode_read_proc,
	.write = aeon_test_mode_write_proc,
};

static const struct file_operations aeon_tx_fullscale_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_tx_fullscale_read_proc,
	.write = aeon_tx_fullscale_write_proc,
};

static const struct file_operations aeon_wol_ctrl = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_wol_ctrl_read_proc,
	.write = aeon_wol_ctrl_write_proc,
};

static const struct file_operations aeon_smi_command = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_smi_command_read_proc,
	.write = aeon_smi_command_write_proc,
};

static const struct file_operations aeon_setirq_en = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_irq_en_read_proc,
	.write = aeon_set_irq_en_write_proc,
};

static const struct file_operations aeon_setirq_clr = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_set_irq_clr_read_proc,
	.write = aeon_set_irq_clr_write_proc,
};

static const struct file_operations aeon_query_irq = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_query_irq_read_proc,
	.write = aeon_query_irq_write_proc,
};

static const struct file_operations aeon_cable_diag = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_cable_diag_read_proc,
	.write = aeon_cable_diag_write_proc,
};

static const struct file_operations aeon_eye_diagram_data = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_eye_diagram_read_proc,
	.write = aeon_eye_diagram_write_proc,
};

static const struct file_operations aeon_force_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_force_mode_read_proc,
	.write = aeon_force_mode_write_proc,
};

static const struct file_operations aeon_parallel_det_cfg = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_parallel_det_read_proc,
	.write = aeon_parallel_det_write_proc,
};

static const struct file_operations aeon_force_mdi_mode = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_force_mdi_mode_read_proc,
	.write = aeon_force_mdi_mode_write_proc,
};

static const struct file_operations aeon_read_log = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_read_log_read_proc,
	.write = aeon_read_log_write_proc,
};

static const struct file_operations aeon_enable_an = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_enable_an_read_proc,
	.write = aeon_enable_an_write_proc,
};

static const struct file_operations as21xxx_dbg_dump = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = as21xxx_dbg_dump_read_proc,
	.write = as21xxx_dbg_dump_write_proc,
};

static const struct file_operations as22xxx_dbg_dump = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = as22xxx_dbg_dump_read_proc,
	.write = as22xxx_dbg_dump_write_proc,
};

static const struct file_operations aeon_restart_sds = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_sds_restart_read_proc,
	.write = aeon_sds_restart_write_proc,
};

static const struct file_operations aeon_ptp_enable_s = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_ptp_enable_read_proc,
	.write = aeon_ptp_enable_write_proc,
};

static const struct file_operations aeon_ptp_ms_s = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_ptp_ms_read_proc,
	.write = aeon_ptp_ms_write_proc,
};

static const struct file_operations aeon_ptp_simplified_enable = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = aeon_ptp_simplified_enable_read_proc,
	.write = aeon_ptp_simplified_enable_write_proc,
};

int as2xxxx_debugfs_init(struct phy_device *phydev)
{
	int ret = 0;
	struct as2xxxx_priv *priv;
	struct dentry *debugfs_root;
	struct an_mdi_cfg *priv_data;

	if (!phydev) {
		pr_err("%s:phydevice is NULL\n", __func__);
		return -EINVAL;
	}

	priv = phydev->priv;
	if (!priv)
		return -ENODEV;

	debugfs_root = debugfs_create_dir(dev_name(&phydev->mdio.dev), NULL);
	if (IS_ERR_OR_NULL(debugfs_root)) {
		phydev_err(phydev, "%s:err at %d\n", __func__, __LINE__);
		return debugfs_root ? PTR_ERR(debugfs_root) : -ENOMEM;
	}

	priv->debugfs_root = debugfs_root;

	/* init the data structure */
	priv_data = &priv->mdi_cfg;
	priv_data->top_spd = 0xF;
	priv_data->eee_spd = 0xFF;
	priv_data->fr_spd = 0xF;
	priv_data->thp_byp = 0xF;
	priv_data->port_type = 0xF;
	priv_data->ms_en = 0xF;
	priv_data->ms_config = 0xF;
	priv_data->nstd_pbo = 0xFF;
	priv_data->smt_spd.enable = 0xF;
	priv_data->smt_spd.retry_limit = 0xF;
	priv_data->trd_ovrd = 0xF;
	priv_data->trd_swap = 0xF;
	priv_data->cfr = 0xF;

	debugfs_create_file("aeon_set_speed_mode", 0644, debugfs_root, phydev,
			    &aeon_set_speed_mode_fops);
	debugfs_create_file("aeon_set_mdi_cfg", 0644, debugfs_root, phydev,
			    &aeon_set_mdi_cfg_fops);
	debugfs_create_file("aeon_set_sds_pcs_cfg", 0644, debugfs_root, phydev,
			    &aeon_set_sds_pcs_cfg_fops);
	debugfs_create_file("aeon_set_sds_pma_cfg", 0644, debugfs_root, phydev,
			    &aeon_set_sds_pma_cfg_fops);
	debugfs_create_file("aeon_fw_version", 0644, debugfs_root, phydev,
			    &aeon_fw_version_fops);
	debugfs_create_file("aeon_restart_an", 0644, debugfs_root, phydev,
			    &aeon_restart_an_fops);
	debugfs_create_file("aeon_set_led", 0644, debugfs_root, phydev,
			    &aeon_set_led_fops);
	debugfs_create_file("aeon_temp_monitor", 0644, debugfs_root, phydev,
			    &aeon_temp_monitor_fops);
	debugfs_create_file("aeon_set_sys_reboot", 0644, debugfs_root, phydev,
			    &aeon_set_sys_reboot_fops);

	if (phy_is_as21xxx(phydev)) {
		debugfs_create_file("aeon_mdc_timing", 0644, debugfs_root, phydev,
				    &aeon_mdc_timing_fops);
		debugfs_create_file("aeon_auto_eee_cfg", 0644, debugfs_root, phydev,
				    &aeon_auto_eee_cfg_fops);
		debugfs_create_file("aeon_pkt_chk_cfg", 0644, debugfs_root, phydev,
				    &aeon_pkt_chk_cfg_fops);
		debugfs_create_file("aeon_sds_wait_eth", 0644, debugfs_root, phydev,
				    &aeon_sds_wait_eth_fops);
		debugfs_create_file("aeon_sds_restart_an", 0644, debugfs_root, phydev,
				    &aeon_sds_restart_an_fops);
		debugfs_create_file("aeon_tx_power_lvl", 0644, debugfs_root, phydev,
				    &aeon_tx_power_lvl);
		debugfs_create_file("aeon_sds2nd_eye_diagram_data", 0644, debugfs_root, phydev,
				    &aeon_sds2nd_eye_diagram_data);
		debugfs_create_file("aeon_sds2nd_enable", 0644, debugfs_root, phydev,
				    &aeon_sds2nd_enable_cfg);
		debugfs_create_file("aeon_sds2nd_eq_cfg", 0644, debugfs_root, phydev,
				    &aeon_sds2nd_eq);
		debugfs_create_file("aeon_sds2nd_mode_cfg", 0644, debugfs_root, phydev,
				    &aeon_sds2nd_mode);
		debugfs_create_file("aeon_normal_retrain", 0644, debugfs_root, phydev,
				    &aeon_normal_retrain);
		debugfs_create_file("aeon_auto_link", 0644, debugfs_root, phydev,
				    &aeon_auto_link);
		debugfs_create_file("aeon_sds_txfir", 0644, debugfs_root, phydev,
				    &aeon_sds_txfir);
		debugfs_create_file("aeon_ra_mode", 0644, debugfs_root, phydev,
				    &aeon_ra_mode);
		debugfs_create_file("aeon_dbg_dump", 0644, debugfs_root, phydev,
				    &as21xxx_dbg_dump);
	} else if (phy_is_as22xxx(phydev)) {
		debugfs_create_file("aeon_dpc_fc", 0644, debugfs_root, phydev,
				    &aeon_dpc_fc);
		debugfs_create_file("aeon_eee_mode", 0644, debugfs_root, phydev,
				    &aeon_dpc_eee);
		debugfs_create_file("aeon_buffer_mode", 0644, debugfs_root, phydev,
				    &aeon_dpc_buffer);
		debugfs_create_file("aeon_eee_clk", 0644, debugfs_root, phydev,
				    &aeon_eee_clk_mode);
		debugfs_create_file("aeon_sds_eq", 0644, debugfs_root, phydev,
				    &aeon_sds_eq_mode);
		debugfs_create_file("aeon_i2c_enable", 0644, debugfs_root, phydev,
				    &aeon_i2c_enable);
		debugfs_create_file("aeon_fifofull_th", 0644, debugfs_root, phydev,
				    &aeon_fifofull_th);
		debugfs_create_file("aeon_tm5_gain", 0644, debugfs_root, phydev,
				    &aeon_tm5_gain);
		debugfs_create_file("aeon_clk_50M_input_sel", 0644, debugfs_root, phydev,
				    &aeon_clk_50M_input_sel);
		debugfs_create_file("aeon_power_mode_sel", 0644, debugfs_root, phydev,
				    &aeon_power_mode_sel);
		debugfs_create_file("aeon_set_sds_rx_losvth", 0644, debugfs_root, phydev,
				    &aeon_set_sds_rx_losvth);
		debugfs_create_file("aeon_set_sds_pol_rvt", 0644, debugfs_root, phydev,
				    &aeon_set_sds_pol_rvt);
		debugfs_create_file("aeon_dbg_dump", 0644, debugfs_root, phydev,
				    &as22xxx_dbg_dump);
		debugfs_create_file("aeon_set_geng_single_spd", 0644, debugfs_root, phydev,
				    &aeon_set_geng_single_spd);
		debugfs_create_file("aeon_synce_enable", 0644, debugfs_root, phydev,
				    &aeon_synce_enable);
		debugfs_create_file("aeon_synce_mode", 0644, debugfs_root, phydev,
				    &aeon_synce_mode);
		debugfs_create_file("aeon_synce_output_clk", 0644, debugfs_root, phydev,
				    &aeon_synce_output_clk);
		debugfs_create_file("aeon_set_100bt_tm_adj", 0644, debugfs_root, phydev,
				    &aeon_set_100bt_tm_adj);
		debugfs_create_file("aeon_10BaseT_test", 0644, debugfs_root, phydev,
				    &aeon_10BaseT_test);
		debugfs_create_file("aeon_set_stable_gphy_data_mode", 0644, debugfs_root, phydev,
				    &aeon_set_stable_gphy_data_mode);
	}

	debugfs_create_file("aeon_read_reg", 0644, debugfs_root, phydev,
			    &aeon_read_reg_fops);
	debugfs_create_file("aeon_write_reg", 0644, debugfs_root, phydev,
			    &aeon_write_reg_fops);
	debugfs_create_file("aeon_get_eth_status", 0644, debugfs_root, phydev,
			    &aeon_get_eth_status_fops);
	debugfs_create_file("aeon_phy_enable", 0644, debugfs_root, phydev,
			    &aeon_phy_enable_fops);
#ifdef DUAL_FLASH
	debugfs_create_file("aeon_burn_flash_image", 0644, debugfs_root, phydev,
			    &aeon_burn_flash_image_fops);
	debugfs_create_file("aeon_erase_flash", 0644, debugfs_root, phydev,
			    &aeon_erase_flash_fops);
#endif
	debugfs_create_file("aeon_traffic_loopback", 0644, debugfs_root, phydev,
			    &aeon_traffic_loopback);
	debugfs_create_file("aeon_test_mode", 0644, debugfs_root, phydev,
			    &aeon_test_mode_fops);
	debugfs_create_file("aeon_tx_fullscale", 0644, debugfs_root, phydev,
			    &aeon_tx_fullscale_fops);
	debugfs_create_file("aeon_wol_ctrl", 0644, debugfs_root, phydev,
			    &aeon_wol_ctrl);
	debugfs_create_file("aeon_smi_command", 0644, debugfs_root, phydev,
			    &aeon_smi_command);
	debugfs_create_file("aeon_setirq_en", 0644, debugfs_root, phydev,
			    &aeon_setirq_en);
	debugfs_create_file("aeon_setirq_clr", 0644, debugfs_root, phydev,
			    &aeon_setirq_clr);
	debugfs_create_file("aeon_query_irq", 0644, debugfs_root, phydev,
			    &aeon_query_irq);
	debugfs_create_file("aeon_cable_diag", 0644, debugfs_root, phydev,
			    &aeon_cable_diag);
	debugfs_create_file("aeon_eye_diagram_data", 0644, debugfs_root, phydev,
			    &aeon_eye_diagram_data);
	debugfs_create_file("aeon_force_mode", 0644, debugfs_root, phydev,
			    &aeon_force_mode);
	debugfs_create_file("aeon_parallel_det", 0644, debugfs_root, phydev,
			    &aeon_parallel_det_cfg);
	debugfs_create_file("aeon_force_mdi_mode", 0644, debugfs_root, phydev,
			    &aeon_force_mdi_mode);
	debugfs_create_file("aeon_read_log", 0644, debugfs_root, phydev,
			    &aeon_read_log);
	debugfs_create_file("aeon_enable_an", 0644, debugfs_root, phydev,
			    &aeon_enable_an);
	debugfs_create_file("aeon_sds_restart", 0644, debugfs_root, phydev,
			    &aeon_restart_sds);
	debugfs_create_file("aeon_ptp_enable", 0644, debugfs_root, phydev,
			    &aeon_ptp_enable_s);
	debugfs_create_file("aeon_ptp_ms", 0644, debugfs_root, phydev,
			    &aeon_ptp_ms_s);
	debugfs_create_file("aeon_ptp_simplified", 0644, debugfs_root, phydev,
			    &aeon_ptp_simplified_enable);
	return ret;
}

void as2xxxx_debugfs_remove(struct phy_device *phydev)
{
	struct as2xxxx_priv *priv;

	if (!phydev || !phydev->priv)
		return;

	priv = phydev->priv;
	debugfs_remove_recursive(priv->debugfs_root);
	priv->debugfs_root = NULL;
}
