// SPDX-License-Identifier: GPL-2.0
/*
 * Driver for Aeonsemi PHY
 *
 * Author: aeonsemi
 *
 * Copyright (C) 2024 Aeonsemi, Inc.
 */
#include <linux/of_mdio.h>
#include <linux/of_address.h>
#include <linux/mii.h>
#include <linux/phy.h>
#include <linux/time.h>
#include <linux/module.h>
#include <linux/timekeeping.h>
#include <linux/timex.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/crc32.h>
#include <linux/kernel.h>
#include <linux/spinlock.h>
#include <linux/interrupt.h>
#include "as2xxxx_api.h"
#include <linux/slab.h>
#include <linux/string.h>
#include "../as2xxxx.h"
#include <linux/types.h>
#include <linux/random.h>

MODULE_DESCRIPTION("Aeonsemi AS2XXXX PHY api drivers");
MODULE_AUTHOR("Aeonsemi");
MODULE_LICENSE("GPL v2");

static void aeon_ipc_sync_parity_unlocked(struct phy_device *phydev);

/******************************************************************************
 * Low-Level MDIO Function Interface
 *****************************************************************************/
static unsigned short aeon_mdio_read_reg(struct phy_device *phydev,
					 unsigned int reg_addr)
{
	unsigned short dev_addr = (reg_addr >> 17) & 0x1F;
	unsigned short phy_reg = (reg_addr >> 1) & 0xFFFF;

	return aeon_cl45_read(phydev, dev_addr, phy_reg);
}

static void aeon_mdio_write_reg(struct phy_device *phydev, unsigned int reg_addr,
			 	unsigned short value)
{
	unsigned short dev_addr = (reg_addr >> 17) & 0x1F;
	unsigned short phy_reg = (reg_addr >> 1) & 0xFFFF;

	aeon_cl45_write(phydev, dev_addr, phy_reg, value);
}

static unsigned short aeon_mdio_read_reg_field(struct phy_device *phydev,
					       unsigned int reg_addr,
					       unsigned short field)
{
	unsigned short val = aeon_mdio_read_reg(phydev, reg_addr);
	unsigned short width = (field & 0xFF);
	unsigned short offset = ((field >> 8) & 0xFF);
	unsigned short mask = ((1 << width) - 1);

	return ((val >> offset) & mask);
}

static void aeon_mdio_write_reg_field(struct phy_device *phydev, unsigned int reg_addr,
				      unsigned short field, unsigned short value)
{
	unsigned short val = aeon_mdio_read_reg(phydev, reg_addr);
	unsigned short width = (field & 0xFF);
	unsigned short offset = ((field >> 8) & 0xFF);
	unsigned short mask = ((1 << width) - 1) << offset;

	val = (val & ~mask) | ((value & ((1 << width) - 1)) << offset);
	aeon_mdio_write_reg(phydev, reg_addr, val);
}

/******************************************************************************
 * Mid-Level IPC Function Interface
 *****************************************************************************/
static void aeon_send_ipc_cmd(struct phy_device *phydev, unsigned short cmd)
{
	aeon_mdio_write_reg(phydev, IPC_CMD_BASEADDR, cmd);
}

static void aeon_set_ipc_data_reg(struct phy_device *phydev, unsigned int len,
				  unsigned short *val)
{
	int ii;

	if (len >= 8)
		len = 8;
	for (ii = 0; ii < len; ii++) {
		aeon_mdio_write_reg(phydev, IPC_DATA0_BASEADDR + 2 * ii,
				    *(val + ii));
	}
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
	/* Clip off opcode value */
	*opcode = (sts & opcode_mask);
	sts = (sts >> IPC_NB_OPCODE);
	/* Clip off size value */
	*size = (sts & size_mask);
	sts = (sts >> IPC_PAYLOAD_NB);
	/* Get parity bit */
	*parity = sts & 1;
}

static void aeon_receive_ipc_data(struct phy_device *phydev, unsigned short len,
				  unsigned short *data)
{
	int ii;
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return;

	mutex_lock(&priv->ipc_lock);

	if (len > 8)
		len = 8;
	for (ii = 0; ii < len; ii++) {
		*(data + ii) = aeon_mdio_read_reg(phydev, IPC_DATA0_BASEADDR +
								  (ii << 1));
	}

	mutex_unlock(&priv->ipc_lock);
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

static void aeon_send_ipc_msg_unlocked(struct phy_device *phydev, unsigned int len,
				       unsigned short *val, short opcode, short size)
{
	unsigned short cmd;

	aeon_set_ipc_data_reg(phydev, len, val);
	aeon_ipc_build_cmd(phydev, &cmd, opcode, size);
	aeon_send_ipc_cmd(phydev, cmd);
}

static void aeon_send_ipc_msg(struct phy_device *phydev, unsigned int len,
			      unsigned short *val, short opcode, short size)
{
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return;
	mutex_lock(&priv->ipc_lock);
	aeon_send_ipc_msg_unlocked(phydev, len, val, opcode, size);
	mutex_unlock(&priv->ipc_lock);
}

static unsigned short aeon_ipc_wait_cmd_done_unlocked(struct phy_device *phydev,
						      unsigned long *ns,
						      unsigned short *ret_size)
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
	while ((par == 0) || ((status != IPC_STS_CMD_SUCCESS) &&
			      (status != IPC_STS_CMD_ERROR))) {
		mdelay(10);
		sts = aeon_get_ipc_status(phydev);
		aeon_ipc_parse_sts(sts, &status, &opcode, ret_size, &ret_par);
		par = (get_par(phydev) != ret_par);

		/* Check return status */
		if (status == IPC_STS_CMD_ERROR)
			break;

		/* Check timeout */
		ktime_get_real_ts64(&t2);
		_ns = (t2.tv_sec - t1.tv_sec) * 1000000000 + t2.tv_nsec -
		       t1.tv_nsec;
		if (_ns > _to)
			break;
	}

	return status;
}

static unsigned short aeon_ipc_wait_cmd_done(struct phy_device *phydev,
					     unsigned long *ns,
					     unsigned short *ret_size)
{
	unsigned short status = 0;
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return IPC_STS_CMD_ERROR;

	mutex_lock(&priv->ipc_lock);
	status = aeon_ipc_wait_cmd_done_unlocked(phydev, ns, ret_size);
	mutex_unlock(&priv->ipc_lock);

	return status;
}

void aeon_ipc_cfg_param_direct(unsigned int data_len, unsigned short *data,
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

	status = aeon_ipc_wait_cmd_done_unlocked(phydev, NULL, &ret_size);
	mutex_unlock(&priv->ipc_lock);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "IPC cfg param direct return status: %x\n",
			status);
	}
}

static unsigned short aeon_ipc_dbg_cmd(struct phy_device *phydev, unsigned short dbg_sec,
				       unsigned short dbg_cmd, unsigned short size)
{
	unsigned short data[8] = {0}, status, ret_size;

	data[0] = (dbg_sec << 8) | dbg_cmd;
	data[1] = size;
	data[2] = 0;
	aeon_send_ipc_msg_unlocked(phydev, 3, data, IPC_OPCODE_DBGCMD, 6);
	status = aeon_ipc_wait_cmd_done_unlocked(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS)
		return IPC_STS_CMD_ERROR;

	return IPC_STS_CMD_SUCCESS;
}

static unsigned short aeon_ipc_wbuf(struct phy_device *phydev,
				    void *write_data,
				    unsigned short write_size,
				    enum ipc_data_type_t write_type,
				    unsigned short write_size_bytes,
				    unsigned short write_size_words)
{
	unsigned short write_ipc_data_array[8] = {0};
	unsigned short *write_ipc_data = (unsigned short *)write_ipc_data_array;
	unsigned short ret_size, status;
	unsigned char *src;
	unsigned int *src_int;
	unsigned short *src_short;
	int i;

	if (write_data && write_size > 0) {
		if (write_type == IPC_DATA_UINT16) {
			for (i = 0; i < write_size; i++) {
				src_short = (unsigned short *)write_data;
				write_ipc_data[i] = src_short[i];
			}
		} else {
			if (write_type == IPC_DATA_UINT8) {
				src = (unsigned char *)write_data;
				for (i = 0; i < write_size; i += 2) {
					write_ipc_data[i / 2] = src[i];
					if (i + 1 < write_size)
						write_ipc_data[i / 2] |= (src[i + 1] << 8);
				}
			} else if (write_type == IPC_DATA_UINT32) {
				src_int = (unsigned int *)write_data;
				for (i = 0; i < write_size; i++) {
					write_ipc_data[i * 2] = src_int[i] & 0xFFFF;
					write_ipc_data[i * 2 + 1] = (src_int[i] >> 16) & 0xFFFF;
				}
			}
		}

		aeon_send_ipc_msg_unlocked(phydev, write_size_words, write_ipc_data,
				  IPC_OPCODE_WBUF, write_size_bytes);
		status = aeon_ipc_wait_cmd_done_unlocked(phydev, NULL, &ret_size);
		if (status != IPC_STS_CMD_SUCCESS) {
			phydev_err(phydev, "Write buffer command failed %x\n", status);
			return IPC_STS_CMD_ERROR;
		}
	}

	return IPC_STS_CMD_SUCCESS;
}

static unsigned short aeon_ipc_poll(struct phy_device *phydev)
{
	unsigned short done = 0, iter = 0, status = 0, ret_size = 0, cmd = 0;

	while ((done == 0) && (iter < MAX_POLL)) {
		aeon_ipc_build_cmd(phydev, &cmd, IPC_OPCODE_POLL, 0);
		aeon_send_ipc_cmd(phydev, cmd);
		status = aeon_ipc_wait_cmd_done_unlocked(phydev, NULL, &ret_size);
		if (status != IPC_STS_CMD_SUCCESS) {
			phydev_err(phydev, "Read buffer command failed %x\n", status);
			return IPC_STS_CMD_ERROR;
		}
		done = aeon_mdio_read_reg(phydev, IPC_DATA0_BASEADDR);

		iter++;
	}

	if (!done) {
		phydev_err(phydev, "IPC poll timeout, max poll %u reached\n", MAX_POLL);
		return IPC_STS_CMD_ERROR;
	}

	return IPC_STS_CMD_SUCCESS;
}

static unsigned short aeon_ipc_recv(struct phy_device *phydev,
				    void *recv_buf,
				    unsigned short recv_size,
				    enum ipc_data_type_t recv_type)
{
	unsigned char *temp_buf = NULL;
	unsigned char *read_target, *p_data;
	unsigned short ctr = 0, status, reg_val, cmd, ret_size;
	unsigned short *dst;
	unsigned int *dst_int;
	int i;
	unsigned int remain;
	unsigned int copy_len;
	unsigned char payload_buf[IPC_PAYLOAD_SIZE];

	if (recv_buf && recv_size > 0) {
		if (recv_type != IPC_DATA_UINT8) {
			temp_buf = kmalloc(recv_size, GFP_KERNEL);
			if (!temp_buf)
				return IPC_STS_CMD_ERROR;

			read_target = temp_buf;
		} else {
			read_target = (unsigned char *)recv_buf;
		}

		while (recv_size > ctr) {
			remain = recv_size - ctr;
			copy_len = min_t(unsigned int, remain, IPC_PAYLOAD_SIZE);

			p_data = read_target + ctr;
			aeon_ipc_build_cmd(phydev, &cmd, IPC_OPCODE_RBUF, 0);
			aeon_send_ipc_cmd(phydev, cmd);
			status = aeon_ipc_wait_cmd_done_unlocked(phydev, NULL, &ret_size);

			if (status != IPC_STS_CMD_SUCCESS) {
				if (recv_type != IPC_DATA_UINT8)
					kfree(temp_buf);
				return IPC_STS_CMD_ERROR;
			}

			for (i = 0; i < IPC_PAYLOAD_WORDS; ++i) {
				reg_val = aeon_mdio_read_reg(phydev, IPC_DATA0_BASEADDR + (i << 1));
				payload_buf[i * 2] = reg_val & 0xFF;
				payload_buf[i * 2 + 1] = (reg_val >> 8) & 0xFF;
			}
			memcpy(p_data, payload_buf, copy_len);

			ctr += copy_len;
		}

		if (recv_type != IPC_DATA_UINT8) {
			if (recv_type == IPC_DATA_UINT16) {
				dst = (unsigned short *)recv_buf;
				for (i = 0; i < recv_size / 2; i++)
					dst[i] = temp_buf[i * 2] | (temp_buf[i * 2 + 1] << 8);
			} else if (recv_type == IPC_DATA_UINT32) {
				dst_int = (unsigned int *)recv_buf;
				for (i = 0; i < recv_size / 4; i++) {
					dst_int[i] = (u32)temp_buf[i * 4] |
							 ((u32)temp_buf[i * 4 + 1] << 8) |
							 ((u32)temp_buf[i * 4 + 2] << 16) |
							 ((u32)temp_buf[i * 4 + 3] << 24);
				}
			}
			kfree(temp_buf);
		}
	}

	return IPC_STS_CMD_SUCCESS;
}

static unsigned short aeon_ipc_operation(struct phy_device *phydev, unsigned short dbg_sec,
					 unsigned short dbg_cmd, void *write_data,
					 unsigned short write_size, enum ipc_data_type_t write_type,
					 void *recv_buf, unsigned short recv_size,
					 enum ipc_data_type_t recv_type)
{
	struct as2xxxx_priv *priv = phydev->priv;
	unsigned short ret = IPC_STS_CMD_ERROR;
	unsigned short write_size_bytes = 0;
	unsigned short write_size_words = 0;

	if (!priv)
		return ret;

	mutex_lock(&priv->ipc_lock);

	if (write_data && write_size > 0) {
		write_size_bytes = write_size * write_type;
		write_size_words = (write_size_bytes + 1) / 2;
	}

	/* Step 1 */
	ret = aeon_ipc_dbg_cmd(phydev, dbg_sec, dbg_cmd, write_size_bytes);
	if (ret != IPC_STS_CMD_SUCCESS) {
		phydev_err(phydev, "AS2xxxx debug command failed %x\n", ret);
		goto out;
	}
	aeon_ipc_sync_parity_unlocked(phydev);

	/* Step 2 */
	ret = aeon_ipc_wbuf(phydev, write_data, write_size, write_type,
				write_size_bytes, write_size_words);
	if (ret != IPC_STS_CMD_SUCCESS) {
		phydev_err(phydev, "AS2xxxx write buffer command failed %x\n", ret);
		goto out;
	}
	aeon_ipc_sync_parity_unlocked(phydev);
	ret = aeon_ipc_poll(phydev);
	if (ret != IPC_STS_CMD_SUCCESS) {
		phydev_err(phydev, "AS2xxxx ipc poll command failed %x\n", ret);
		goto out;
	}

	/* Step 3 */
	ret = aeon_ipc_recv(phydev, recv_buf, recv_size, recv_type);
	if (ret != IPC_STS_CMD_SUCCESS) {
		if (dbg_cmd != CFG_SDS_EYE_SCAN)
			phydev_err(phydev, "AS2xxxx ipc recv command failed %x\n", ret);
		else
			/* Special handling for the Eye Scan command: The execution time of this
			 * operation exceeds the maximum wait time of a single IPC transaction. A
			 * non-success status code returned during this process is normal behavior
			 * and does not represent an IPC communication error.
			 */
			phydev_info(phydev, "AS2xxxx eye scan wait ...\n");
		goto out;
	}
	aeon_ipc_sync_parity_unlocked(phydev);

out:
	mutex_unlock(&priv->ipc_lock);
	return ret;
}

/******************************************************************************
 * Top-Level Public Function Interface
 *****************************************************************************/
/* as21xxx specific api start*/
void aeon_pkt_chk_cfg(unsigned short enable, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_DPC_PKT_CHK;
	data[1] = CFG_DPC_PKT_CHK;
	data[2] = enable;
	data[3] = 0;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_auto_eee_cfg(unsigned short enable, unsigned int idle_th,
		       struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 5;

	data[0] = CFG_AUTO_EEE;
	data[1] = CFG_AUTO_EEE;
	data[2] = enable;
	data[3] = idle_th & 0xFFFF;
	data[4] = (idle_th >> 16) & 0xFFFF;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_sds_wait_eth_cfg(unsigned short sds_wait_eth_delay,
			   struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 5;

	data[0] = CFG_DPC_SDS_WAIT_ETH;
	data[1] = CFG_DPC_SDS_WAIT_ETH;
	data[2] = sds_wait_eth_delay;
	data[3] = 2;
	data[4] = 1;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_sds_restart_an(struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 1;

	data[0] = CFG_SDS_RESTART_AN;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_set_tx_power_lvl(unsigned short gain, struct phy_device *phydev)
{
	unsigned short data[8], data_size;

	data[0] = gain;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_TM5_GAIN_IDX, data,
			   data_size, IPC_DATA_UINT16, NULL, 0, IPC_DATA_UINT8);
}

void aeon_sds2nd_enable(unsigned short enable, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;
	/* the order should match firmware cfg parameter sequence. */
	data[0] = CFG_SDS2ND_EN;
	data[1] = CFG_SDS2ND_EN;
	data[2] = enable;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_sds2nd_eq_cfg(unsigned short vga, unsigned short slc, unsigned short ctle,
			unsigned short dfe, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 6;
	/* the order should match firmware cfg parameter sequence. */
	data[0] = CFG_SDS2ND_EQ;
	data[1] = CFG_SDS2ND_EQ;
	data[2] = vga;
	data[3] = slc;
	data[4] = ctle;
	data[5] = dfe;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_sds2nd_mode_cfg(unsigned short pcs_mode, unsigned short sds_spd, unsigned short op_mode,
			  struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 5;
	/* the order should match firmware cfg parameter sequence. */
	data[0] = CFG_SDS2ND_MODE;
	data[1] = CFG_SDS2ND_MODE;
	data[2] = pcs_mode;
	data[3] = sds_spd;
	data[4] = op_mode;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_normal_retrain_cfg(unsigned short enable, struct phy_device *phydev)
{
	unsigned short data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_NORMAL_RETRAIN_ABI, data,
			   data_size, IPC_DATA_UINT16, NULL, 0, IPC_DATA_UINT8);
}

void aeon_ipc_auto_link_ena(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_AUTO_LINK, CFG_AUTO_LINK_ENA, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_ipc_auto_link_cfg(unsigned char link_type, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = link_type;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_AUTO_LINK, CFG_AUTO_LINK_CFG, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_ipc_sds_txfir(unsigned char sds_id, unsigned char pre, unsigned char main,
			unsigned char post, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = sds_id;
	data[1] = pre;
	data[2] = main;
	data[3] = post;
	data_size = 4;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, CFG_SDS_TXFIR_SET, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_sds_pcs_set_cfg(unsigned char pcs_sel, unsigned char sds_spd,
			  unsigned char op_mode, struct phy_device *phydev)
{
	unsigned char data[8], data_size = 0;
	unsigned short dbg_cmd = 0;

	data[0] = pcs_sel;
	data[1] = sds_spd;

	if (phy_is_as21xxx(phydev)) {
		data[2] = op_mode;
		dbg_cmd = CFG_DPC_SET_CFG;
		data_size = 3;
	} else if (phy_is_as22xxx(phydev)) {
		dbg_cmd = CFG_DPC_SDS_SET_CFG;
		data_size = 2;
	} else {
		phydev_err(phydev, "Unknown PHY for sds pcs config\n");
		return;
	}

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, dbg_cmd, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_sds_pcs_get_cfg(unsigned char *pcs_sel, unsigned char *sds_spd,
			  struct phy_device *phydev)
{
	unsigned char cfg[16] = {0};
	unsigned short dbg_cmd = 0, recv_size = 0;

	if (phy_is_as21xxx(phydev)) {
		dbg_cmd = CFG_DPC_GET_CFG;
		recv_size = 3;
	} else if (phy_is_as22xxx(phydev)) {
		dbg_cmd = CFG_DPC_SDS_GET_CFG;
		recv_size = 2;
	} else {
		phydev_err(phydev, "Unknown PHY for sds pcs get\n");
		return;
	}

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, dbg_cmd, NULL,
			   0, IPC_DATA_UINT8, cfg, recv_size, IPC_DATA_UINT8);

	*pcs_sel = cfg[0];
	*sds_spd = cfg[1];
}

void aeon_ra_mode_shift(unsigned char enable, struct phy_device *phydev)
{
	unsigned short data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, IPC_CMD_RA_SET_CFG, data,
			   data_size, IPC_DATA_UINT16, NULL, 0, IPC_DATA_UINT8);
}

void aeon_ra_mode_get(unsigned char *cfg, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, IPC_CMD_RA_GET_CFG, NULL,
			   0, IPC_DATA_UINT8, cfg, 1, IPC_DATA_UINT8);
}

void aeon_ipc_cnt_dump(unsigned int *revc_buf, struct phy_device *phydev)
{
	unsigned char iter = 0;

	if (phy_is_as21xxx(phydev)) {
		aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_NGPHY_CNT_DUMP, NULL,
				0, IPC_DATA_UINT8, revc_buf,
				IPC_DATA_UINT32 * IPC_DUMP_NGPHY_NUM, IPC_DATA_UINT32);
		iter = IPC_DUMP_NGPHY_NUM;
		aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_CNT_GET, NULL,
				0, IPC_DATA_UINT8, revc_buf + iter,
				IPC_DATA_UINT32 * IPC_DUMP_CU_AN_NUM, IPC_DATA_UINT32);
		iter += IPC_DUMP_CU_AN_NUM;
		aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_CNT_DUMP, NULL,
				0, IPC_DATA_UINT8, revc_buf + iter,
				IPC_DATA_UINT32 * IPC_DUMP_DPC_NUM, IPC_DATA_UINT32);
	} else if (phy_is_as22xxx(phydev)) {
		aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DP_PKT_DUMP, NULL,
				0, IPC_DATA_UINT8, revc_buf,
				IPC_DATA_UINT32 * IPC_DP_DUMP_NUM, IPC_DATA_UINT32);
	}
}

void aeon_ipc_cnt_clr(struct phy_device *phydev)
{
	if (phy_is_as21xxx(phydev)) {
		aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_CNT_CLR, NULL,
				0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
		aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_NGPHY_CNT_CLR, NULL,
				0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
		aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_CNT_CLR, NULL,
				0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
	} else if (phy_is_as22xxx(phydev)) {
		aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DP_PKT_CLR, NULL,
			   0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
	}
}

void aeon_ipc_enable_sds_loopback(struct phy_device *phydev)
{
	unsigned short value = 0;

	value = aeon_cl45_read(phydev, 0x1e, 0x2);
	value |= BIT(15);
	aeon_cl45_write(phydev, 0x1e, 0x2, value);

	value = aeon_cl45_read(phydev, 1, 0x808a);
	value &= ~BIT(0);
	value |= (BIT(1) | BIT(10) | BIT(11));
	value &= ~BIT(12);
	aeon_cl45_write(phydev, 1, 0x808a, value);

	msleep(1000);

	value = aeon_cl45_read(phydev, 3, 0x8829);
	value |= BIT(7);
	aeon_cl45_write(phydev, 3, 0x8829, value);

	msleep(1000);

	value = aeon_cl45_read(phydev, 3, 0x8829);
	value |= BIT(1);
	aeon_cl45_write(phydev, 3, 0x8829, value);

	msleep(1000);
}
/* as21xxx specific api end*/

/* as22xxx specific api start*/
void aeon_dpc_fc_cfg(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = enable;
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_SUPPORT_FC_SET, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_dpc_fc_cfg_get(unsigned char *enable, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_SUPPORT_FC_GET, NULL,
			   0, IPC_DATA_UINT8, enable, 1, IPC_DATA_UINT8);
}

void aeon_dpc_eee_mode(unsigned char eee_mode, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = eee_mode;
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_EEE_SET_CFG, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_dpc_eee_mode_get(unsigned char *eee_mode, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_EEE_GET_CFG, NULL,
			   0, IPC_DATA_UINT8, eee_mode, 1, IPC_DATA_UINT8);
}

void aeon_dpc_buffer_mode(unsigned char buffer_mode, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = buffer_mode;
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_BUFFER_SET_CFG, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_dpc_buffer_mode_get(unsigned char *buffer_mode, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_BUFFER_GET_CFG, NULL,
			   0, IPC_DATA_UINT8, buffer_mode, 1, IPC_DATA_UINT8);
}

void aeon_dpc_eee_clk_mode(unsigned char clk_mode, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = clk_mode;
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_EEE_CLK_STOP_CAP, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_dpc_eq_cfg(unsigned char vga, unsigned char slc, unsigned char ctle,
		     unsigned char dfe, unsigned char ffe, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = vga;
	data[1] = slc;
	data[2] = ctle;
	data[3] = dfe;
	data[4] = ffe;
	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, CFG_PHY_SET_SDS_EQ, data,
			   5, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_dpc_eq_cfg_get(unsigned char *eq_cfg, struct phy_device *phydev)
{
	unsigned char cfg[16] = {0};

	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, CFG_PHY_GET_SDS_EQ, NULL,
			   0, IPC_DATA_UINT8, cfg, 5, IPC_DATA_UINT8);

	eq_cfg[0] = cfg[0];
	eq_cfg[1] = cfg[1];
	eq_cfg[2] = cfg[2];
	eq_cfg[3] = cfg[3];
	eq_cfg[4] = cfg[4];
}

void aeon_pkt_fifo_full_th(unsigned short enable,
			   unsigned short rx_th,
			   unsigned short tx_th,
			   struct phy_device *phydev)
{
	unsigned short data[8] = {0};

	data[0] = enable;
	data[1] = rx_th;
	data[2] = tx_th;

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_PKT_FIFO_FULL_TH, data,
			   3, IPC_DATA_UINT16, NULL, 0, IPC_DATA_UINT8);
}

void aeon_pkt_fifo_full_th_get(unsigned short *rx_th,
			       unsigned short *tx_th,
			       struct phy_device *phydev)
{
	unsigned short cfg[8] = {0};

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_PKT_FIFO_FULL_TH_GET, NULL,
			   0, IPC_DATA_UINT8, cfg, 16, IPC_DATA_UINT16);

	*rx_th = cfg[0];
	*tx_th = cfg[1];
}

void aeon_ipc_testmode5_gain_idx(unsigned char gain_idx, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = gain_idx;

	aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_TM5_GAIN_IDX, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_get_ldpc_err(unsigned short *ldpc_err, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, DBG_GET_LDPC_ERR, NULL,
			   0, IPC_DATA_UINT8, ldpc_err, IPC_DATA_UINT16 * 1, IPC_DATA_UINT16);
}

void aeon_get_re_an_cnt(unsigned int *re_an_cnt, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_CNT_GET, NULL,
			   0, IPC_DATA_UINT8, re_an_cnt, IPC_DATA_UINT32 * 1, IPC_DATA_UINT32);
}

void aeon_clr_re_an_cnt(struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_CNT_CLR, NULL,
			   0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT32);
}

void aeon_get_cfr_cnt(unsigned short *cfr_cnt, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_NGPHY_CFR_CNT, NULL,
			   0, IPC_DATA_UINT8, cfr_cnt, IPC_DATA_UINT16 * 1, IPC_DATA_UINT16);
}

void aeon_clr_cfr_cnt(struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_NGPHY, CFG_NGPHY_CFR_CNT_CLR, NULL,
			   0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT16);
}

void aeon_get_cl37_an_stat(unsigned short *cl37_an, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, DBG_CL37_AN_STAT, NULL,
			   0, IPC_DATA_UINT8, cl37_an, IPC_DATA_UINT16 * 2, IPC_DATA_UINT16);
}

void aeon_get_sds_link_status(unsigned char *sds_link, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, DBG_SDS_LINK_STAT, NULL,
			   0, IPC_DATA_UINT8, sds_link, IPC_DATA_UINT8 * 2, IPC_DATA_UINT8);
}

void aeon_get_sds_link_down_cnt(unsigned int *sds_link_down, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, DBG_SDS_LINK_DOWN_CNT, NULL,
			   0, IPC_DATA_UINT8, sds_link_down, IPC_DATA_UINT32 * 1, IPC_DATA_UINT32);
}

void aeon_clr_sds_link_down_cnt(struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, DBG_SDS_CLR_LINK_DOWN_CNT, NULL,
			   0, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT32);
}

void aeon_get_dp_snr(unsigned int *snr, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, DBG_CFG_COM, DBG_GET_DP_SNR, NULL,
			   0, IPC_DATA_UINT8, snr, IPC_DATA_UINT32 * 4, IPC_DATA_UINT32);
}

void aeon_get_eth_status(unsigned char *eth_stat, struct phy_device *phydev)
{
	aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, DBG_ETH_STATUS, NULL,
			   0, IPC_DATA_UINT8, eth_stat, IPC_DATA_UINT8 * 3, IPC_DATA_UINT8);
}

void aeon_set_pwr_mode(unsigned char pwr_mode, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = pwr_mode;

	aeon_ipc_operation(phydev, DGB_SYS, DBG_SYS_PWR_MODE, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_sds_rx_losvth(unsigned char sds_rx_losvth, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = sds_rx_losvth;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, CFG_SDS_RX_LOSVTH, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

int as22xxx_sds_rx_losvth_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	if (!strcmp(cmdinfo->cmd, "sds_rx_losvth")) {
		if (cmdinfo->argc != 1)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_sds_rx_losvth(cmdinfo->args[0], phydev);
	} else {
		return -EINVAL;
	}
	return 0;
}

void aeon_sds_pol_invert(unsigned char tx, unsigned char rx, struct phy_device *phydev)
{
	unsigned char data[2] = {0};

	data[0] = tx;
	data[1] = rx;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, CFG_SDS_PMA_POL_INVERT, data,
			   2, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

int aeon_sds_pol_invert_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	if (!strcmp(cmdinfo->cmd, "sds_pol_rvt")) {
		if (cmdinfo->argc != 2)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_sds_pol_invert(cmdinfo->args[0], cmdinfo->args[1], phydev);
	} else {
		return -EINVAL;
	}
	return 0;
}

int aeon_100bt_tm_adj(int adj_add, struct phy_device *phydev)
{
	int val;
	int adj;

	val = aeon_cl45_read(phydev, 2, 0x301);
	if (val < 0)
		return val;

	adj = (val >> 8) & 0xf;

	adj += adj_add;
	if (adj > 15)
		adj = 15;
	if (adj < 0)
		adj = 0;

	val = (val & ~(0xf << 8)) | (adj << 8);

	aeon_cl45_write(phydev, 2, 0x301, val);

	val = aeon_cl45_read(phydev, 2, 0x301);
	if (val < 0)
		return val;

	adj = (val >> 8) & 0xf;

	return val;
}

void aeon_set_gphy_stable_data_mode(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[1] = {0};

	data[0] = enable;
	aeon_ipc_operation(phydev, IPC_DBGCMD_GPHY, IPC_CMD_STABLE_DATA_MODE, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

int aeon_set_gphy_stable_data_mode_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	if (!strcmp(cmdinfo->cmd, "stable_gphy")) {
		if (cmdinfo->argc != 1)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_set_gphy_stable_data_mode(cmdinfo->args[0], phydev);
	} else {
		return -EINVAL;
	}
	return 0;
}

/* as22xxx specific api end*/

void aeon_set_rmt_lpbk_cfg(unsigned char mode, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = mode;

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_DPC_SET_CFG, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

int aeon_set_rmt_lpbk_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	unsigned short value;

	if (!strcmp(cmdinfo->cmd, "eth")) {
		aeon_ipc_sync_parity(phydev);
		aeon_sds_pcs_set_cfg(NORMAL, 3, 0, phydev);
		aeon_set_rmt_lpbk_cfg(RMT_LPBK, phydev);
		msleep(300);
		aeon_sds_restart(0, phydev);
		msleep(300);
		aeon_sds_restart(0, phydev);
		pr_info("  Set eth loopback successfully\n");
	} else if (!strcmp(cmdinfo->cmd, "sds")) {
		value = aeon_cl45_read(phydev, 0x1e, 0x2);
		value |= BIT(15);
		aeon_cl45_write(phydev, 0x1e, 0x2, value);

		value = aeon_cl45_read(phydev, 0x1, 0x90a);
		value &= ~BIT(0);
		value |= BIT(1);
		value &= ~(0x7 << 10);
		value |= ((3 & 0x7) << 10);
		aeon_cl45_write(phydev, 0x1, 0x90a, value);

		msleep(100);

		value = aeon_cl45_read(phydev, 3, 0x8829);
		value |= BIT(7);
		aeon_cl45_write(phydev, 3, 0x8829, value);

		msleep(200);

		value = aeon_cl45_read(phydev, 3, 0x8829);
		value |= BIT(1);
		aeon_cl45_write(phydev, 3, 0x8829, value);

		msleep(100);

		value = aeon_cl45_read(phydev, 0x1e, 0x2);
		value &= ~BIT(15);
		aeon_cl45_write(phydev, 0x1e, 0x2, value);
		pr_info("  Set sds loopback successfully\n");
	} else {
		return -EINVAL;
	}
	return 0;
}

void aeon_set_geng_single_spd_en(unsigned char en, struct phy_device *phydev)
{
	unsigned char data[8] = {0};

	data[0] = en;

	aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_GENG_SINGLE_SPD, data,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

int aeon_set_geng_single_spd_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	if (!strcmp(cmdinfo->cmd, "single_spd")) {
		if (cmdinfo->argc != 1)
			return -EINVAL;
		aeon_ipc_sync_parity(phydev);
		aeon_set_geng_single_spd_en(cmdinfo->args[0], phydev);
	} else {
		return -EINVAL;
	}
	return 0;
}

void aeon_synce_enable_cfg(unsigned char enable, unsigned char run, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data[1] = run;
	data_size = 2;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, IPC_SYNCE_ENABLE, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_synce_mode_cfg(unsigned char mode, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = mode;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, IPC_SYNCE_MODE, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_synce_enable_get(unsigned char *enable, struct phy_device *phydev)
{
	unsigned char cfg[16] = {0};
	unsigned short recv_size = 2;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, IPC_SYNCE_ENABLE_GET, NULL,
			   0, IPC_DATA_UINT8, cfg, recv_size, IPC_DATA_UINT8);
	*enable = cfg[0];
}

void aeon_synce_mode_get(unsigned char *mode, struct phy_device *phydev)
{
	unsigned char cfg[16] = {0};
	unsigned short recv_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, IPC_SYNCE_MODE_GET, NULL,
			   0, IPC_DATA_UINT8, cfg, recv_size, IPC_DATA_UINT8);
	*mode = cfg[0];
}

unsigned short aeon_synce_fsm_sts(struct phy_device *phydev)
{
	unsigned short sts[8] = {0};
	unsigned short recv_size = 2;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, IPC_SYNCE_FSM_STS, NULL,
			   0, IPC_DATA_UINT8, sts, recv_size, IPC_DATA_UINT16);

	return sts[0];
}

int aeon_synce_enable_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	unsigned char recv = 0;
	unsigned short index = 0;

	if (!strcmp(cmdinfo->cmd, "synce_enable")) {
		if (cmdinfo->argc != 2)
			return -EINVAL;

		if (cmdinfo->args[0] < 0 || cmdinfo->args[0] > 1) {
			pr_info("Set synce enable fail, enable value is from 0 to 1!\n");
			return -EFAULT;
		}

		if (cmdinfo->args[1] < 0 || cmdinfo->args[1] > 1) {
			pr_info("Set synce run fail, run value is from 0 to 1!\n");
			return -EFAULT;
		}

		aeon_ipc_sync_parity(phydev);
		aeon_synce_enable_cfg(cmdinfo->args[0], cmdinfo->args[1], phydev);

		if ((cmdinfo->args[1] == 1) && (cmdinfo->args[0] == 1)) {
			for (index = 0; index < TRACKING_WAITING_ONE_MINUTE; index++) {
				if (aeon_synce_fsm_sts(phydev) == 5)  {
					pr_info("Set synce enable successfully!\n");
					break;
				}
				mdelay(100);
			}
		} else if ((cmdinfo->args[1] == 0) && (cmdinfo->args[0] == 1)) {
			for (index = 0; index < TRACKING_WAITING_ONE_MINUTE; index++) {
				if (aeon_synce_fsm_sts(phydev) == 1) {
					pr_info("Disable synce enable successfully!\n");
					break;
				}
				mdelay(100);
			}
		} else {
			for (index = 0; index < TRACKING_WAITING_ONE_MINUTE; index++) {
				if (aeon_synce_fsm_sts(phydev) == 0) {
					pr_info("Disable synce enable successfully!\n");
					break;
				}
				mdelay(100);
			}
		}

		if (index == TRACKING_WAITING_ONE_MINUTE)
			pr_info("Disable synce enable fail!\n");
	} else if (!strcmp(cmdinfo->cmd, "synce_enable_get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_synce_enable_get(&recv, phydev);
		pr_info("  chip synce_status is %d\n", recv);
	} else {
		return -EINVAL;
	}

	return 0;
}

int aeon_synce_mode_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	unsigned char recv = 0;

	if (!strcmp(cmdinfo->cmd, "synce_mode")) {
		if (cmdinfo->argc != 1)
			return -EINVAL;

		if (cmdinfo->args[0] < 0 || cmdinfo->args[0] > 2) {
			pr_info("Set synce mode fail, mode value is from 0 to 2!\n");
			return -EINVAL;
		}

		aeon_ipc_sync_parity(phydev);
		aeon_synce_mode_cfg(cmdinfo->args[0], phydev);
		pr_info("Set synce mode successfully!\n");
	} else if (!strcmp(cmdinfo->cmd, "synce_mode_get")) {
		aeon_ipc_sync_parity(phydev);
		aeon_synce_mode_get(&recv, phydev);
		pr_info("  chip synce_mode is %d\n", recv);
	} else {
		return -EINVAL;
	}

	return 0;
}

void aeon_synce_output_jtcl_clk(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, CFG_SYNCE_CLK_JITTER_CLEAN, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_synce_output_wo_jtcl_clk(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, CFG_SYNCE_CLK_WO_JITTER_CLEAN, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_synce_lock_ignore(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SYNCE, CFG_SYNCE_LOCK_IGNORE, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

int aeon_synce_output_clk_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	if (!strcmp(cmdinfo->cmd, "synce_jtcl")) {
		if (cmdinfo->argc != 1)
			return -EINVAL;

		if (cmdinfo->args[0] < 0 || cmdinfo->args[0] > 1) {
			pr_info("Set synce output clk, value is from 0 to 1!\n");
			return -EINVAL;
		}

		aeon_ipc_sync_parity(phydev);
		aeon_synce_output_jtcl_clk(cmdinfo->args[0], phydev);
		pr_info("Set synce output jitter clean clk successfully!\n");
	} else if (!strcmp(cmdinfo->cmd, "synce_wo_jtcl")) {
		aeon_ipc_sync_parity(phydev);
		aeon_synce_output_wo_jtcl_clk(cmdinfo->args[0], phydev);
		pr_info("Set synce output without jitter clean clk successfully!\n");
	} else if (!strcmp(cmdinfo->cmd, "synce_lock_ignore")) {
		aeon_ipc_sync_parity(phydev);
		aeon_synce_lock_ignore(cmdinfo->args[0], phydev);
		pr_info("Set synce lock ignore successfully!\n");
	} else {
		return -EINVAL;
	}

	return 0;
}

static void set_pkt_gen_cfg(unsigned char mode, unsigned short val, struct phy_device *phydev)
{
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x1, mode);
	aeon_mdio_write_reg(phydev, 0x7E2010, val);
}

static void aeon_write_dp_reg_en(unsigned char dp_read, unsigned char origin, struct phy_device *phydev)
{
	if (dp_read)
		aeon_cl45_write(phydev, 0x1e, 0x0002, origin | 0x8000);
	else
		aeon_cl45_write(phydev, 0x1e, 0x0002, origin);
}

static void aeon_pkt_clr(unsigned char origin, struct phy_device *phydev)
{
	aeon_write_dp_reg_en(1, origin, phydev);
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x901, 1);
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x901, 0);
	aeon_write_dp_reg_en(0, origin, phydev);
	aeon_mdio_write_reg_field(phydev, 0x3C0110, 0x1, 1);
	aeon_mdio_write_reg_field(phydev, 0x3C0110, 0x1, 0);
}

static void pkt_gen_mem_mode_cfg(struct xgmii_word_t *words, size_t word_count, struct phy_device *phydev,
				 unsigned char test, unsigned char origin)
{
	size_t i = 0;
	unsigned long txd;
	unsigned char txc;
	/* sds_pkt_clr */
	aeon_pkt_clr(origin, phydev);
	aeon_write_dp_reg_en(1, origin, phydev);

	set_pkt_gen_cfg(0x1, 0xc000, phydev);
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0xF01, 0);
	aeon_mdio_write_reg_field(phydev, 0x7E206C, 0x8, word_count - 1);

	for (i = 0; i < word_count; i++) {
		txd = words[i].txd_word;
		txc = words[i].txc_mask;
		/* xgmii_data_u = (txc_mask << 64) | txd_word */
		aeon_mdio_write_reg(phydev, 0x7E200C, (unsigned short)(((unsigned int)txc << 8) | ((txd >> 56) & 0xFF)));
		aeon_mdio_write_reg(phydev, 0x7E200A, (unsigned short)((txd >> 40) & 0xFFFF));
		aeon_mdio_write_reg(phydev, 0x7E2008, (unsigned short)((txd >> 24) & 0xFFFF));
		aeon_mdio_write_reg(phydev, 0x7E2006, (unsigned short)((txd >> 8)  & 0xFFFF));
		aeon_mdio_write_reg(phydev, 0x7E200E, (unsigned short)(txd & 0xFF));
	}

	set_pkt_gen_cfg(0x0, 0x4000, phydev);
	/* pkt_clk_sel */
	aeon_mdio_write_reg_field(phydev, 0x421400, 0x602, 3);
	aeon_mdio_write_reg_field(phydev, 0x7E2004, 0x4, 4);

	/* pkt_gen_avg_ipg */
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x301, 0);
	aeon_mdio_write_reg(phydev, 0x7E2042, 0); // pkt_len = 0
	aeon_mdio_write_reg_field(phydev, 0x7E204E, 0x3, 3); // pkt_type = 3
	aeon_mdio_write_reg_field(phydev, 0x7E2022, 0x8, 0); // ipg = 0
	aeon_mdio_write_reg(phydev, 0x7E207E, 0); // pkt_num = 0
	aeon_mdio_write_reg_field(phydev, 0x7E20B4, 0xF01, 0);
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x101, 0);
	aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x301, 1);

	if (test) {
		mdelay(200);
		aeon_mdio_write_reg_field(phydev, 0x7E2020, 0x301, 0);
		aeon_pkt_clr(origin, phydev);
	}
}

static void calc_eth_fcs(const unsigned char *frame_bytes, size_t len, unsigned char out[4])
{
	unsigned int crc32_val;

	crc32_val = crc32_le(0xFFFFFFFF, frame_bytes, len) ^ 0xFFFFFFFF;

	/* to_bytes(4, byteorder='little') */
	out[0] = (unsigned char)(crc32_val & 0xFF);
	out[1] = (unsigned char)((crc32_val >> 8) & 0xFF);
	out[2] = (unsigned char)((crc32_val >> 16) & 0xFF);
	out[3] = (unsigned char)((crc32_val >> 24) & 0xFF);
}

static void build_xgmii_words(const unsigned char *frame_bytes, size_t frame_len,
			      size_t idle_bytes,
			      struct xgmii_word_t **out_words, size_t *out_count)
{
	/* 1. no padding */
	size_t raw_len = 1 /*START*/ + 6 /*PREAMBLE*/ + 1 /*SFD*/
						+ frame_len + 1 /*TERMINATE*/ + idle_bytes;
	/* 2. padding */
	size_t pad = (8 - (raw_len % 8)) % 8;
	size_t total_len = raw_len + pad;
	size_t word_count = total_len / 8;
	size_t idx = 0, temp, lane;
	unsigned long txd_word = 0;
	unsigned char txc_mask = 0, byte, ctrl;
	unsigned char *xgmii_symbols = kmalloc(total_len, GFP_KERNEL);
	unsigned char *xgmii_ctrl = kmalloc(total_len, GFP_KERNEL);
	struct xgmii_word_t *words = kmalloc(word_count * sizeof(struct xgmii_word_t), GFP_KERNEL);

	if (!xgmii_symbols || !xgmii_ctrl || !words) {
		kfree(xgmii_symbols);
		kfree(xgmii_ctrl);
		kfree(words);
		return;
	}

	xgmii_symbols[idx] = XGMII_START;
	xgmii_ctrl[idx] = 1;
	idx++;

	for (temp = 0; temp < 6; temp++) {
		xgmii_symbols[idx] = XGMII_PREAMBLE;
		xgmii_ctrl[idx] = 0;
		idx++;
	}
	xgmii_symbols[idx] = XGMII_SFD;
	xgmii_ctrl[idx] = 0;
	idx++;

	memcpy(&xgmii_symbols[idx], frame_bytes, frame_len);
	memset(&xgmii_ctrl[idx], 0, frame_len);
	idx += frame_len;

	xgmii_symbols[idx] = XGMII_TERMINATE;
	xgmii_ctrl[idx] = 1;
	idx++;

	for (temp = 0; temp < idle_bytes; temp++) {
		xgmii_symbols[idx] = XGMII_IDLE;
		xgmii_ctrl[idx] = 1;
		idx++;
	}

	for (temp = 0; temp < pad; temp++) {
		xgmii_symbols[idx] = XGMII_IDLE;
		xgmii_ctrl[idx] = 1;
		idx++;
	}

	for (temp = 0; temp < word_count; temp++) {
		txd_word = 0;
		txc_mask = 0;
		for (lane = 0; lane < 8; lane++) {
			byte = xgmii_symbols[temp * 8 + lane];
			ctrl = xgmii_ctrl[temp * 8 + lane];

			txd_word |= ((unsigned long)byte) << (lane * 8);
			txc_mask |= (unsigned char)((ctrl & 0x1) << lane);
		}
		words[temp].txd_word = txd_word;
		words[temp].txc_mask = txc_mask;
	}

	kfree(xgmii_symbols);
	kfree(xgmii_ctrl);

	*out_words = words;
	*out_count = word_count;
}

void aeon_10Base_Te_test(unsigned char payload_mode, struct phy_device *phydev)
{
	int data_len = 1020, i, val;
	static unsigned char frame_byte[1020], frame_with_fcs[1024];
	unsigned char fcs[4];
	struct xgmii_word_t *words = NULL;
	size_t word_count = 0;
	unsigned int rand_seed;

	if (payload_mode == 0) {
		for (i = 0; i < data_len; i++) {
			rand_seed = get_random_u32();
			frame_byte[i] = (unsigned char)(rand_seed % 256);
		}
	} else if (payload_mode == 0) {
		memset(frame_byte, 0x0, data_len);
	}
	calc_eth_fcs(frame_byte, data_len, fcs);
	memcpy(frame_with_fcs, frame_byte, 1020);
	memcpy(frame_with_fcs + data_len, fcs, 4);
	build_xgmii_words(frame_with_fcs, data_len + 4, 500, &words, &word_count);
	aeon_mdio_write_reg(phydev, 0x71022, 0x1a5);
	mdelay(20);
	val = aeon_cl45_read(phydev, 0x1e, 0x0002);
	pkt_gen_mem_mode_cfg(words, word_count, phydev, 1, val);
	pkt_gen_mem_mode_cfg(words, word_count, phydev, 0, val);
	aeon_cl45_write(phydev, 0x1e, 0x0002, val);
	kfree(words);
}

static void aeon_dpc_set_cfg(unsigned char op_mode, struct phy_device *phydev)
{
	unsigned char data[8], data_size = 0;
	unsigned short dbg_cmd = 0;

	data[0] = op_mode;

	if (phy_is_as22xxx(phydev)) {
		dbg_cmd = CFG_DPC_MODE_CFG;
		data_size = 1;
	} else {
		phydev_err(phydev, "Unknown PHY for op_mode config\n");
		return;
	}

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, dbg_cmd, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

static void aeon_start_stop_dpc_fsm(unsigned short enable, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 2;

	data[0] = CFG_DPC_FSM_START;
	data[1] = enable;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

int aeon_10Base_Te_test_proc(const char *val_string, struct parsed_cmd *cmdinfo, struct phy_device *phydev)
{
	if (!strcmp(cmdinfo->cmd, "10MTest")) {
		if (cmdinfo->argc != 1)
			return -EINVAL;

		if (cmdinfo->args[0] < 0 || cmdinfo->args[0] > 1) {
			pr_info("Mode is from 0 to 1!\n");
			return -EINVAL;
		}
		aeon_dpc_set_cfg(2, phydev);
		aeon_sds_pcs_set_cfg(0, 3, 2, phydev);
		aeon_start_stop_dpc_fsm(0, phydev);
		mdelay(20);
		aeon_start_stop_dpc_fsm(1, phydev);
		aeon_set_man_mdi(phydev);
		aeon_cu_an_set_top_spd(MDI_CFG_SPD_T10, phydev);
		aeon_cu_an_enable(0, phydev);
		aeon_mdio_write_reg_field(phydev, 0xFFFE0, 0xA01, 1);
		msleep(200);
		aeon_10Base_Te_test(cmdinfo->args[0], phydev);
		pr_info("Set 10Base Te test successfully!\n");
	} else {
		return -EINVAL;
	}

	return 0;
}

#ifdef DUAL_FLASH
static void aeon_ipc_send_bulk_write(unsigned int mem_addr, unsigned int size,
									struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short msg[4] = { mem_addr & 0xffff, mem_addr >> 16,
				size & 0xffff, size >> 16 };
	struct device *dev = phydev_dev(phydev);

	aeon_send_ipc_msg(phydev, 4, msg, IPC_CMD_BULK_WRITE, 8);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "IPC send bulk write command failed %x\n", status);
		return;
	}
}

static void aeon_ipc_send_bulk_data(unsigned short bw_type, unsigned short size,
				 void *data, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	struct device *dev = phydev_dev(phydev);
	/* ipc data register is 16 bits, total 16 bytes per call. */
	switch (bw_type) {
	case BW8:
		size = (size + 1) / 2;
		break;
	case BW32:
		size = size * 2;
		break;
	case BW16:
	default:
		break;
	}

	aeon_send_ipc_msg(phydev, size, (unsigned short *)data,
			  IPC_CMD_BULK_DATA, size * 2);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "IPC Bulk data command failed: %x\n", status);
		return;
	}
}

int aeon_ipc_sys_cpu_info(unsigned short sub_cmd, unsigned int flash_addr,
			  unsigned int mem_addr, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short cfg[5] = { 0 };
	int val = 0;
	struct device *dev = phydev_dev(phydev);

	cfg[0] = sub_cmd;
	if (sub_cmd == IPC_CMD_SYS_CPU_IMAGE_CHECK) {
		cfg[1] = flash_addr & 0xFFFF;
		cfg[2] = (flash_addr >> 16) & 0xFFFF;
		cfg[3] = mem_addr & 0xFFFF;
		cfg[4] = (mem_addr >> 16) & 0xFFFF;
	}

	aeon_send_ipc_msg(phydev, 5, cfg, IPC_CMD_SYS_CPU, 10);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "spu info command failed %x\n", status);
		return 1;
	}
	if (sub_cmd == IPC_CMD_SYS_CPU_IMAGE_CHECK) {
		aeon_receive_ipc_data(phydev, 1, cfg);
		val = cfg[0];
	} else if (sub_cmd == IPC_CMD_SYS_IMAGE_OFST) {
		aeon_receive_ipc_data(phydev, 2, cfg);
		val = cfg[0] + (cfg[1] << 16);
	}
	return val;
}

void aeon_ipc_set_fsm_mode(unsigned short fsm, unsigned short mode,
			   struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_NG_PHYCTRL;
	data[1] = IPC_CMD_CFG_PHYCTRL_PAUSED;
	data[2] = fsm;
	data[3] = mode;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_write_flash(unsigned int flash_addr, unsigned int mem_addr,
			  unsigned short size, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short cfg[5] = { 0 };
	struct device *dev = phydev_dev(phydev);

	cfg[0] = flash_addr & 0xFFFF;
	cfg[1] = flash_addr >> 16;
	cfg[2] = mem_addr & 0xFFFF;
	cfg[3] = mem_addr >> 16;
	cfg[4] = size;

	aeon_send_ipc_msg(phydev, 5, cfg, IPC_CMD_FLASH_WRITE, 10);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "write flash command failed %x\n", status);
		return;
	}
}

void aeon_ipc_erase_flash(unsigned int flash_addr, unsigned int size,
			  unsigned short mode, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned long ts = MAX_WAIT_IPC_TIMER;
	unsigned long *_to = &ts;
	unsigned short cfg[5] = { 0 };
	struct device *dev = phydev_dev(phydev);

	if (!size || flash_addr >= FLASH_CHIP_SIZE || size > FLASH_CHIP_SIZE - flash_addr) {
		phydev_err(phydev, "invalid flash range: addr=0x%x size=0x%x\n", flash_addr, size);
		return;
	}

	if ((flash_addr + size) >= FLASH_CHIP_SIZE)
		size = FLASH_CHIP_SIZE - flash_addr - 1;

	cfg[0] = flash_addr & 0xFFFF;
	cfg[1] = flash_addr >> 16;
	cfg[2] = size & 0xFFFF;
	cfg[3] = size >> 16;
	cfg[4] = mode;

	aeon_send_ipc_msg(phydev, 5, cfg, IPC_CMD_FLASH_ERASE, 10);
	status = aeon_ipc_wait_cmd_done(phydev, _to, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "erase flash command failed %x\n", status);
		return;
	}
}

int aeon_update_flash(const char *firmware, unsigned int flash_start,
		      struct phy_device *phydev)
{
	int sector_ofst, ret;
	unsigned char *buf = NULL;
	unsigned short *wdata;
	unsigned int image_size, program_size;
	unsigned int temp_mem_addr = 0x33e000, flash_addr;
	unsigned short crc, dlen;
	const struct firmware *fw = NULL;
	struct device *dev = phydev_dev(phydev);
	size_t total, data_ofst, copy_sz;

	aeon_ipc_set_fsm_mode(CFG_FSM_NGPHY, 0, phydev);
	aeon_ipc_set_fsm_mode(CFG_FSM_GPHY, 0, phydev);
	aeon_ipc_set_fsm_mode(CFG_FSM_CU_AN, 0, phydev);
	aeon_ipc_set_fsm_mode(CFG_FSM_DPC, 0, phydev);
	aeon_ipc_set_fsm_mode(CFG_FSM_SS, 0, phydev);

	ret = request_firmware_direct(&fw, firmware, dev);
	if (ret < 0) {
		dev_err(dev, "failed to load flash bin %s, ret: %d\n", firmware, ret);
		return ret;
	}
	crc = ~crc32(~0, fw->data, fw->size);
	dev_info(dev, "%s: crc32=0x%x\n", firmware, crc);

	if (!fw->size || flash_start >= FLASH_CHIP_SIZE || fw->size > FLASH_CHIP_SIZE - flash_start) {
		phydev_err(phydev, "firmware does not fit flash: start=0x%x size=%zu\n", flash_start, fw->size);
		ret = -EFBIG;
		goto out_release;
	}

	image_size = ALIGN((unsigned int)fw->size, 4);
	program_size = ALIGN(image_size, FLASH_SECTOR_SIZE);

	/*
	 * The last iteration still writes a full FLASH_SECTOR_SIZE,
	 * so check program_size instead of only image_size.
	 */
	if (program_size > FLASH_CHIP_SIZE - flash_start) {
		phydev_err(phydev, "sector-aligned image exceeds flash: 0x%x bytes\n", program_size);
		ret = -EFBIG;
		goto out_release;
	}

	buf = kzalloc(FLASH_SECTOR_SIZE, GFP_KERNEL);
	if (!buf) {
		ret = -ENOMEM;
		goto out_release;
	}
	wdata = (unsigned short *)buf;

	/* erase first */
	sector_ofst = 0;
	aeon_ipc_erase_flash(flash_start, program_size, ERASE_MODE_BLOCK, phydev);

	while ((sector_ofst << 12) < image_size) {
		flash_addr = flash_start + FLASH_SECTOR_SIZE * sector_ofst;
		dlen = 0;

		data_ofst = (size_t)sector_ofst * FLASH_SECTOR_SIZE;
		memset(buf, 0, FLASH_SECTOR_SIZE);
		if (data_ofst < fw->size) {
			copy_sz = min_t(size_t, fw->size - data_ofst, FLASH_SECTOR_SIZE);
			memcpy(buf, fw->data + data_ofst, copy_sz);
		}
		total = min_t(size_t, (image_size - data_ofst) / sizeof(*wdata),
			FLASH_SECTOR_SIZE / sizeof(*wdata));

		dev_info(dev, "sector_ofst : %u", sector_ofst);
		dev_info(dev, "  data_ofst : 0x%zx\n", data_ofst);
		dev_info(dev, "flash_addr : 0x%x\n", flash_addr);

		dev_info(dev, "Origin params : %u  %u  %u  %u  %u  %u  %u  %u\n",
			 *(wdata), *(wdata + 1), *(wdata + 2), *(wdata + 3),
			 *(wdata + 4), *(wdata + 5), *(wdata + 6), *(wdata + 7));

		aeon_ipc_send_bulk_write(temp_mem_addr, FLASH_SECTOR_SIZE,
					 phydev);
		/* upload to system memory */
		while (dlen < total) {
			if ((total - dlen) > 8) {
				aeon_ipc_send_bulk_data(BW16, 8, wdata + dlen,
							phydev);
				dlen += 8;
			} else if ((total - dlen) > 0) {
				aeon_ipc_send_bulk_data(BW16, total - dlen,
							wdata + dlen, phydev);
				dlen = total;
			}
		}
		sector_ofst++;

		/* write to flash */
		aeon_ipc_write_flash(flash_addr, temp_mem_addr,
				     FLASH_SECTOR_SIZE, phydev);
	}

	kfree(buf);
out_release:
	release_firmware(fw);
	return ret;
}

void aeon_burn_image(unsigned char include_bootloader,
		     struct phy_device *phydev)
{
	unsigned int new_addr = 0, old_addr = 0;
	struct device *dev = phydev_dev(phydev);
	int ofst;
	/* Disable WDT */
	aeon_ipc_set_wdt(0, phydev);
	if (include_bootloader == 0) {
		ofst = aeon_ipc_sys_cpu_info(IPC_CMD_SYS_IMAGE_OFST, new_addr,
					     old_addr, phydev);
		if (ofst == 0 || ofst == IMAGE2_OFST) {
			new_addr = IMAGE1_HDR_OFST;
			old_addr = IMAGE2_HDR_OFST;
		} else if (ofst == IMAGE1_OFST) {
			new_addr = IMAGE2_HDR_OFST;
			old_addr = IMAGE1_HDR_OFST;
		}
		dev_info(dev, "new_addr: %u, old_addr : %u\n", new_addr, old_addr);
		aeon_update_flash(FLASH_BIN, new_addr, phydev);
		ofst = aeon_ipc_sys_cpu_info(IPC_CMD_SYS_CPU_IMAGE_CHECK,
					     new_addr, 0x33d000, phydev);
		if (ofst) {
			aeon_update_flash(CLR_FLASH_IMAGE, old_addr, phydev);
		} else {
			dev_err(dev, "check image failed\n");
			return;
		}
	} else {
		aeon_update_flash(BOOT_LOADER_BIN, new_addr, phydev);
	}
	/* Enable WDT */
	aeon_ipc_set_wdt(1, phydev);
}
#endif

static void aeon_ipc_sync_parity_unlocked(struct phy_device *phydev)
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
		_ns = (t2.tv_sec - t1.tv_sec) * 1000000000 + t2.tv_nsec -
		       t1.tv_nsec;
		if (_ns > _to)
			break;
	}

	if (par == 0) {
		dev_err(dev, "IPC sync failure: NOOP 3, sts: %x\n",
			aeon_get_ipc_status(phydev));
	}
}

void aeon_ipc_sync_parity(struct phy_device *phydev)
{
	struct as2xxxx_priv *priv = phydev->priv;

	if (!priv)
		return;

	mutex_lock(&priv->ipc_lock);
	aeon_ipc_sync_parity_unlocked(phydev);
	mutex_unlock(&priv->ipc_lock);
}

void aeon_ipc_get_fw_version(char *version, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short data = IPC_CMD_INFO_VERSION;
	struct device *dev = phydev_dev(phydev);

	aeon_send_ipc_msg(phydev, 1, &data, IPC_CMD_INFO, 2);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "get FW version command failed %x\n", status);
		return;
	}
	aeon_receive_ipc_data(phydev, 8, (unsigned short *)version);
}

void aeon_cu_an_set_top_spd(unsigned short top_spd, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_TOP_SPD;
	data[2] = top_spd;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_restart(struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 2;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_RESTART;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_set_eee_spd(unsigned short speed_mode,
			    struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_EEE_SPD;
	data[2] = speed_mode;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_set_trd_swap(unsigned short en, unsigned short trd_swap, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_TRD_SWAP;
	data[2] = en;
	data[3] = trd_swap;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_set_ms_cfg(unsigned short port_type, unsigned short ms_man_en,
			   unsigned short ms_man_val, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 5;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_MS_CFG;
	data[2] = port_type;
	data[3] = ms_man_en;
	data[4] = ms_man_val;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_get_ms_cfg(unsigned short *ms_related_cfg,
			   struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 2;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_GET_MS_CFG;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
	aeon_receive_ipc_data(phydev, 3, (unsigned short *)ms_related_cfg);
}

void aeon_cu_an_set_cfr(unsigned short cfr, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_CU_AN;
	data[1] = IPC_CMD_CU_AN_CFR;
	data[2] = cfr;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_set_fast_retrain(unsigned short speed_mode,
				 unsigned short thp_bypass,
				 struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_FR_SPD;
	data[2] = speed_mode >> 4;
	data[3] = thp_bypass;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_enable_downshift(unsigned short enable,
				 unsigned short retry_limit,
				 struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_DS;
	data[2] = enable;
	data[3] = retry_limit;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_sds_pma_set_cfg(unsigned short vga_adapt, unsigned short slc_adapt,
			  unsigned short ctle_adapt, unsigned short dfe_adapt,
			  struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 6;
	/* the order should match firmware cfg parameter sequence. */
	data[0] = CFG_SDS_PMA;
	data[1] = CFG_SDS_PMA;
	data[2] = vga_adapt;
	data[3] = slc_adapt;
	data[4] = ctle_adapt;
	data[5] = dfe_adapt;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_enable_aeon_oui(unsigned short nstd_pbo,
				struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_AEON_OUI;
	data[2] = nstd_pbo;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_eye_scan(unsigned char sds_id, unsigned char grp,
		       unsigned short *revc_buf, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	if (phy_is_as21xxx(phydev)) {
		data[0] = sds_id;
		data[1] = grp;
		data_size = 2;
	} else if (phy_is_as22xxx(phydev)) {
		data[0] = grp;
		data_size = 1;
	} else {
		phydev_err(phydev, "Unknown PHY for eye scan\n");
		return;
	}

	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, CFG_SDS_EYE_SCAN, data,
			   data_size, IPC_DATA_UINT8, revc_buf,
			   EYE_STRIDE * 2, IPC_DATA_UINT16);
}

void aeon_ipc_log_size(unsigned short *msg_size, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 1;
	unsigned short ret_size, status;

	data[0] = CFG_LOG_SIZE;

	aeon_send_ipc_msg(phydev, reg_num, data, IPC_CMD_LOG, reg_num * 2);
	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		pr_info("get log size command failed %x\n", status);
		return;
	}

	aeon_receive_ipc_data(phydev, 1, msg_size);
}

int aeon_ipc_read_log(unsigned short size,
		      unsigned short pos,
		      char *buf,
		      struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 2;
	unsigned short ret_size, status;
	unsigned short word_cnt;
	unsigned short tmp_buf[IPC_PAYLOAD_WORDS];

	if (!buf || size == 0 || size > IPC_PAYLOAD_SIZE)
		return -EINVAL;

	data[0] = CFG_LOG_READ;
	data[1] = size;

	aeon_send_ipc_msg(phydev, reg_num, data, IPC_CMD_LOG, reg_num * 2);
	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		pr_info("get log size command failed %x\n", status);
		return -EFAULT;
	}

	word_cnt = DIV_ROUND_UP(size, 2);
	/* hardware upper limit is 8 words */
	if (word_cnt > IPC_PAYLOAD_WORDS)
		word_cnt = IPC_PAYLOAD_WORDS;
	aeon_receive_ipc_data(phydev, word_cnt, tmp_buf);
	/* copy exact requested byte count */
	memcpy(buf + pos, tmp_buf, size);

	return 0;
}

void aeon_ipc_log_clean(struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 1;
	unsigned short ret_size, status;

	data[0] = CFG_LOG_CLEAN;
	aeon_send_ipc_msg(phydev, reg_num, data, IPC_CMD_LOG, reg_num * 2);
	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS)
		pr_info("get log size command failed %x\n", status);
}

void aeon_ipc_temp_monitor(unsigned short sub_cmd, unsigned short params,
			   unsigned short *temperature,
			   struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_TEMP_MON;
	data[1] = sub_cmd;
	data[2] = params;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
	if (sub_cmd == 0x4)
		aeon_receive_ipc_data(phydev, 3, (unsigned short *)temperature);
}

void aeon_ipc_set_led_cfg(unsigned short led0, unsigned short led1,
			  unsigned short led2, unsigned short led3,
			  unsigned short led4, unsigned short polarity,
			  unsigned short blink, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short cfg[7] = {
		led0, led1, led2, led3, led4, polarity, blink
	};
	struct device *dev = phydev_dev(phydev);

	aeon_send_ipc_msg(phydev, 7, cfg, IPC_CMD_SET_LED, 14);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS)
		dev_err(dev, "set led command failed %x\n", status);
}

int aeon_read_status(struct phy_device *phydev)
{
	int ret = 0, reg = 0;
	unsigned char hcd_status = 0;

	phydev->speed = SPEED_UNKNOWN;
	phydev->duplex = DUPLEX_UNKNOWN;
	phydev->pause = 1;
	phydev->asym_pause = 1;

	reg = aeon_mdio_read_reg(phydev, AN_REG_GIGA_STD_STATUS_BASEADDR);

	if (reg & BMSR_LSTATUS) {
		phydev->link = 1;
		hcd_status = aeon_mdio_read_reg_field(phydev, 0xF0010, 0x804);
		switch (hcd_status) {
		case 0xE:
			phydev->speed = SPEED_10000;
			phydev->duplex = DUPLEX_FULL;
			break;
		case 0xD:
			phydev->speed = SPEED_5000;
			phydev->duplex = DUPLEX_FULL;
			break;
		case 0xC:
			phydev->speed = SPEED_2500;
			phydev->duplex = DUPLEX_FULL;
			break;
		case 0xB:
			phydev->speed = SPEED_1000;
			phydev->duplex = DUPLEX_FULL;
			break;
		case 0xA:
			phydev->speed = SPEED_100;
			phydev->duplex = DUPLEX_FULL;
			break;
		case 0x3:
			phydev->speed = SPEED_1000;
			phydev->duplex = DUPLEX_HALF;
			break;
		case 0x2:
			phydev->speed = SPEED_100;
			phydev->duplex = DUPLEX_HALF;
			break;
		default:
			break;
		}
	} else {
		phydev->link = 0;
	}

	return ret;
}

void aeon_ipc_set_sys_reboot(struct phy_device *phydev)
{
	unsigned short data = IPC_CMD_SYS_REBOOT;

	aeon_send_ipc_msg(phydev, 1, &data, IPC_CMD_SYS_CPU, 2);
}

void aeon_ipc_phy_enable_mode(unsigned short enable, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short cfg[2] = { IPC_CMD_SYS_CPU_PHY_ENABLE, enable };
	struct device *dev = phydev_dev(phydev);

	aeon_send_ipc_msg(phydev, 2, cfg, IPC_CMD_SYS_CPU, 4);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "IPC set phy return status: %x\n", status);
		return;
	}
}

void aeon_get_phy_enable_mode(unsigned short *enable, struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short cfg[1] = { IPC_CMD_GET_SYS_CPU_PHY_ENABLE };
	struct device *dev = phydev_dev(phydev);

	aeon_send_ipc_msg(phydev, 1, cfg, IPC_CMD_SYS_CPU, 2);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "IPC set phy return status: %x\n", status);
		return;
	}
	aeon_receive_ipc_data(phydev, 1, enable);
}

void aeon_ipc_ng_test_mode(unsigned short test_mode, unsigned short tone,
			   struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_NG_PHYCTRL;
	data[1] = IPC_CMD_CFG_NG_TESTMODE;
	data[2] = test_mode;
	data[3] = tone;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_cu_an_enable(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_ENABLE, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_set_man_mdi(struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_MAN_MDI;
	data[2] = 1;
	data[3] = MDI;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_set_man_mdix(struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_MAN_MDI;
	data[2] = 1;
	data[3] = MDIX;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_set_man_duplex(unsigned short duplex, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 4;

	data[0] = CFG_CU_AN;
	data[1] = MDI_CFG_CU_AN_DUPLEX;
	data[2] = 1;
	data[3] = duplex;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ng_test_mode(unsigned short top_spd, unsigned short test_mode,
		       unsigned short tone, struct phy_device *phydev)
{
	unsigned short ms = 1;

	aeon_ipc_ng_test_mode(0, 0, phydev);
	/* switch speed */
	aeon_cu_an_set_top_spd(top_spd, phydev);
	/* enable AN */
	aeon_cu_an_enable(1, phydev);
	/* restart AN */
	aeon_cu_an_restart(phydev);
	mdelay(500);
	if (test_mode == 3)
		ms = 0;
	aeon_cu_an_set_ms_cfg(0, 1, ms, phydev);
	aeon_set_man_mdi(phydev);
	aeon_ipc_ng_test_mode(test_mode, tone, phydev);
	mdelay(10);
	/* disable AN */
	aeon_cu_an_enable(0, phydev);
	mdelay(10);
	aeon_mdio_write_reg_field(phydev, 0xF014E, 0x4, 0);
	aeon_mdio_write_reg_field(phydev, 0xF014C, 0xC01, 1);
	mdelay(10);
	aeon_mdio_write_reg_field(phydev, 0xF014C, 0xC01, 0);
}

void aeon_1g_test_mode(unsigned short test_mode, struct phy_device *phydev)
{
	unsigned short ms = 1;
	/* enable AN */
	aeon_cu_an_enable(1, phydev);
	aeon_mdio_write_reg_field(phydev, 0xFFFD2, 0xD03, 0);
	/* restart AN */
	aeon_cu_an_restart(phydev);
	mdelay(500);
	if (test_mode == 3)
		ms = 0;
	aeon_cu_an_set_ms_cfg(0, 1, ms, phydev);
	aeon_set_man_mdi(phydev);
	/* switch speed */
	aeon_cu_an_set_top_spd(MDI_CFG_SPD_T1G, phydev);
	aeon_mdio_write_reg_field(phydev, 0xFFFD2, 0xD03, test_mode);
	/* disable AN */
	aeon_cu_an_enable(0, phydev);
}

void aeon_100m_test_mode(struct phy_device *phydev)
{
	/* enable AN */
	aeon_cu_an_enable(1, phydev);
	aeon_cu_an_set_ms_cfg(0, 1, 0, phydev);
	aeon_set_man_mdi(phydev);
	/* set full duplex */
	aeon_set_man_duplex(1, phydev);
	/* switch speed */
	aeon_cu_an_set_top_spd(MDI_CFG_SPD_T100, phydev);
	/* disable AN */
	aeon_cu_an_enable(0, phydev);
}

void aeon_ipc_set_wol(unsigned short en, unsigned short *val,
		      struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 5;

	data[0] = CFG_WOL;
	data[1] = en;
	data[2] = val[0];
	data[3] = val[1];
	data[4] = val[2];

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_smi_command(unsigned short *val, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_SMI_COMMAND;
	data[1] = val[0];
	data[2] = val[1];

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_irq_en(unsigned short *val, struct phy_device *phydev)
{
	struct device *dev = phydev_dev(phydev);
	unsigned short status = 0;
	unsigned short ret_size;
	unsigned short data[8], reg_num = 5;

	data[0] = IPC_CMD_IRQ_EN;
	data[1] = val[0];
	data[2] = val[1];
	data[3] = val[2];
	data[4] = val[3];

	aeon_send_ipc_msg(phydev, reg_num, data, IPC_CMD_CFG_IRQ, reg_num * 2);
	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "set irq en command failed %x\n", status);
		return;
	}
}

void aeon_ipc_irq_clr(unsigned short val, struct phy_device *phydev)
{
	struct device *dev = phydev_dev(phydev);
	unsigned short status = 0;
	unsigned short ret_size;
	unsigned short data[8], reg_num = 2;

	data[0] = IPC_CMD_IRQ_CLR;
	data[1] = val;

	aeon_send_ipc_msg(phydev, reg_num, data, IPC_CMD_CFG_IRQ, reg_num * 2);
	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "set irq clr command failed %x\n", status);
		return;
	}
}

void aeon_ipc_irq_query(unsigned short *irq, struct phy_device *phydev)
{
	struct device *dev = phydev_dev(phydev);
	unsigned short status = 0;
	unsigned short ret_size;
	unsigned short data[8], reg_num = 1;

	data[0] = IPC_CMD_IRQ_QUERY;

	aeon_send_ipc_msg(phydev, reg_num, data, IPC_CMD_CFG_IRQ, reg_num * 2);
	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "set irq query command failed %x\n", status);
		return;
	}
	aeon_receive_ipc_data(phydev, 1, (unsigned short *)irq);
}

void aeon_ipc_set_tx_fullscale_delta(unsigned short speed,
				     unsigned short *delta,
				     struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 5, i = 0;

	data[0] = CFG_NG_PHYCTRL;
	data[1] = IPC_CMD_CFG_TX_FULLSCALE;
	data[2] = speed;
	for (i = 0; i < 4; i++) {
		data[3] = i;
		data[4] = *(delta + i);

		aeon_ipc_cfg_param_direct(reg_num, data, phydev);
	}
}

void aeon_ipc_get_tx_fullscale_delta(unsigned short speed,
				     unsigned short *delta,
				     struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 3;

	data[0] = CFG_NG_PHYCTRL;
	data[1] = IPC_CMD_GET_TX_FULLSCALE;
	data[2] = speed;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
	aeon_receive_ipc_data(phydev, 4, (unsigned short *)delta);
}

void aeon_ipc_set_wdt(unsigned short en, struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 2;

	data[0] = CFG_WDT;
	data[1] = en;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_read_mem(unsigned short addr1, unsigned short addr2,
		       unsigned short num, unsigned short *params,
		       struct phy_device *phydev)
{
	unsigned short status, ret_size;
	unsigned short cfg[3] = {addr1, addr2, num};
	struct device *dev = phydev_dev(phydev);

	aeon_send_ipc_msg(phydev, 3, cfg, IPC_CMD_RMEM16, 6);

	status = aeon_ipc_wait_cmd_done(phydev, NULL, &ret_size);
	if (status != IPC_STS_CMD_SUCCESS) {
		dev_err(dev, "read mem command failed %x\n", status);
		return;
	}
	aeon_receive_ipc_data(phydev, num, (unsigned short *)params);
}

void aeon_ipc_set_mac_cnt(unsigned long long mac_tot_cnt, unsigned long long mac_crc_cnt,
			  struct phy_device *phydev)
{
	unsigned short data[8], reg_num = 6;

	data[0] = CFG_MAC_CNT;
	data[1] = IPC_CMD_MAC_TOT;
	data[2] = mac_tot_cnt & 0xFFFF;
	data[3] = (mac_tot_cnt >> 16) & 0xFFFF;
	data[4] = (mac_tot_cnt >> 32) & 0xFFFF;
	data[5] = (mac_tot_cnt >> 48) & 0xFFFF;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
	mdelay(2);

	data[0] = CFG_MAC_CNT;
	data[1] = IPC_CMD_MAC_CRC;
	data[2] = mac_crc_cnt & 0xFFFF;
	data[3] = (mac_crc_cnt >> 16) & 0xFFFF;
	data[4] = (mac_crc_cnt >> 32) & 0xFFFF;
	data[5] = (mac_crc_cnt >> 48) & 0xFFFF;

	aeon_ipc_cfg_param_direct(reg_num, data, phydev);
}

void aeon_ipc_cable_diag(unsigned short sub_cmd, unsigned short *data_rcv, unsigned short mode,
			 struct phy_device *phydev)
{
	unsigned short data[8], data_size = 0, data_num = 0;
	unsigned short ipc_cmd_cable_diag_get = 0, ipc_cmd_cable_diag_set = 0;

	data[0] = mode;

	if (phy_is_as21xxx(phydev)) {
		ipc_cmd_cable_diag_get = IPC_CMD_CABLE_DIAG_GET_AS21XXX;
		ipc_cmd_cable_diag_set = IPC_CMD_CABLE_DIAG_SET_AS21XXX;
	} else if (phy_is_as22xxx(phydev)) {
		ipc_cmd_cable_diag_get = IPC_CMD_CABLE_DIAG_GET_AS22XXX;
		ipc_cmd_cable_diag_set = IPC_CMD_CABLE_DIAG_SET_AS22XXX;
	} else {
		phydev_err(phydev, "Unknown PHY for cable diag\n");
		return;
	}

	if (sub_cmd == IPC_CMD_CABLE_DIAG_CHAN_LEN ||
		sub_cmd == IPC_CMD_CABLE_DIAG_PPM_OFST ||
		sub_cmd == IPC_CMD_CABLE_DIAG_SNR_MARG ||
		sub_cmd == IPC_CMD_CABLE_DIAG_CHAN_SKW) {
		data_num = 16;
	} else if (sub_cmd == ipc_cmd_cable_diag_get) {
		data_num = 16;
	} else if (sub_cmd == ipc_cmd_cable_diag_set) {
		data_size = 1;
	}

	aeon_ipc_operation(phydev, CFG_CABLE_DIAG, sub_cmd, data,
			   data_size, IPC_DATA_UINT16, data_rcv, data_num, IPC_DATA_UINT16);
}

void aeon_parallel_det(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_CU_AN, IPC_CMD_CU_AN_PARA_DET, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_sds_restart(unsigned char sds_id, struct phy_device *phydev)
{
	unsigned char data[8], data_size;
	unsigned short cfg_sds_rst = 0;

	if (phy_is_as21xxx(phydev))
		cfg_sds_rst = CFG_SDS_RST_AS21XXX;
	else if (phy_is_as22xxx(phydev))
		cfg_sds_rst = CFG_SDS_RST_AS22XXX;
	else
		return;

	data[0] = sds_id;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_SDS, cfg_sds_rst, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_ptp_enable(unsigned char enable, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = enable;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_PTP, CFG_PTP_ENABLE, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_ptp_ms(unsigned char ms, struct phy_device *phydev)
{
	unsigned char data[8], data_size;

	data[0] = ms;
	data_size = 1;

	aeon_ipc_operation(phydev, IPC_DBGCMD_PTP, CFG_PTP_MODE, data,
			   data_size, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

unsigned short aeon_ptp_fsm_sts(struct phy_device *phydev)
{
	unsigned short sts[8] = {0};
	unsigned short recv_size = 2;

	aeon_ipc_operation(phydev, IPC_DBGCMD_PTP, GET_PTP_FSM_STS, NULL,
			   0, IPC_DATA_UINT8, sts, recv_size, IPC_DATA_UINT16);

	return sts[0];
}

void aeon_set_sds_wait_eth(unsigned char sds_wait_eth, struct phy_device *phydev)
{
	unsigned char cfg[16] = {0};

	cfg[0] = sds_wait_eth;
	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, CFG_SDS_WAIT_ETH, cfg,
			   1, IPC_DATA_UINT8, NULL, 0, IPC_DATA_UINT8);
}

void aeon_get_sds_wait_eth(unsigned char *sds_wait_eth, struct phy_device *phydev)
{
	unsigned char cfg[16] = {0};

	aeon_ipc_operation(phydev, IPC_DBGCMD_DPC, GET_SDS_WAIT_ETH, NULL,
			   0, IPC_DATA_UINT8, cfg, 1, IPC_DATA_UINT8);
	*sds_wait_eth = cfg[0];
}
