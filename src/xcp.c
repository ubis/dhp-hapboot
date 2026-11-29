/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * XCP slave for flashing: CONNECT, DISCONNECT, GET_STATUS, SYNCH, SET_MTA,
 * the PROGRAM commands with master block mode, BUILD_CHECKSUM and
 * USER_CMD SET_TX_ID and GET_INFO.
 */

#include "xcp.h"

#include <string.h>
#include <zephyr/app_version.h>
#include <zephyr/sys/printk.h>

#include "bootctl.h"
#include "flashbuf.h"
#include "image.h"

static struct {
	bool     connected;
	uint8_t  cto[XCP_MAX_DATA];
	uint8_t  cto_len;
	uint32_t mta;
	uint8_t  block_left;  /* bytes still due in a PROGRAM block */
	uint8_t  block_last;  /* count of the last block frame taken */
	bool     block_first; /* only the block's first frame taken */
	bool     block_broken;
	uint32_t prog_total;
	uint32_t prog_done;
	int      prog_pct;
} x;

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void res(uint8_t len)
{
	x.cto[0]  = XCP_PID_RES;
	x.cto_len = len;
}

static void err(uint8_t code)
{
	x.cto[0]  = XCP_PID_ERR;
	x.cto[1]  = code;
	x.cto_len = 2;
}

/* drawing takes the UART about 2 ms, so only where the host waits for the
 * answer, and only when the percentage moved */
static void progress(uint32_t n, bool draw)
{
	char bar[21];
	int  pct;

	x.prog_done += n;

	if (!x.prog_total || !draw) {
		return;
	}

	pct = (int)(((uint64_t)x.prog_done * 100) / x.prog_total);
	if (pct > 100) {
		pct = 100;
	}

	if (pct == x.prog_pct) {
		return;
	}

	x.prog_pct = pct;

	for (int i = 0; i < 20; i++) {
		bar[i] = (i < pct / 5) ? '#' : ' ';
	}

	bar[20] = '\0';
	printk("\r[%s] %d%%", bar, pct);
}

static void session_reset(void)
{
	x.mta          = 0;
	x.block_left   = 0;
	x.block_last   = 0;
	x.block_broken = false;
	x.prog_total   = 0;
	x.prog_done    = 0;
	x.prog_pct     = -1;
	fb_session_reset();
}

void xcp_init(void)
{
	memset(&x, 0, sizeof(x));
}

static void xcp_connect(void)
{
	printk("Connected to host\r\n");

	x.connected = true;
	session_reset();

	x.cto[1] = XCP_RES_PGM;
	x.cto[2] = XCP_COMM_MODE_BASIC;
	x.cto[3] = XCP_CTO_PACKET_LEN;
	x.cto[4] = (uint8_t)XCP_DTO_PACKET_LEN;
	x.cto[5] = (uint8_t)(XCP_DTO_PACKET_LEN >> 8);
	x.cto[6] = XCP_VERSION_PROTOCOL_LAYER >> 8;
	x.cto[7] = XCP_VERSION_TRANSPORT_LAYER >> 8;
	res(8);
}

static void xcp_disconnect(void)
{
	printk("Disconnected\r\n");
	x.connected = false;
	session_reset();
	bootctl_disconnected();
	res(1);
}

/* no session state to report, no resource protected */
static void cmd_get_status(void)
{
	memset(&x.cto[1], 0, 5);
	res(6);
}

static void cmd_synch(void)
{
	err(XCP_ERR_CMD_SYNCH);
}

static void cmd_set_mta(const uint8_t *d, uint8_t size)
{
	if (size < 8) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	x.mta = rd32(&d[4]);
	res(1);
}

static void cmd_program_start(void)
{
	printk("Programming mode started\r\n");
	/* a new programming session: forget anything not yet started */
	fb_session_reset();
	x.cto[1] = 0;
	x.cto[2] = XCP_COMM_MODE_MASTER_BLOCK;
	x.cto[3] = XCP_CTO_PACKET_LEN;
	x.cto[4] = XCP_MAX_BS_PGM;
	x.cto[5] = 0; /* ST_MIN */
	x.cto[6] = 0; /* QUEUE_SIZE */
	res(7);
}

static void cmd_program_clear(const uint8_t *d, uint8_t size)
{
	uint32_t len;

	if (size < 8) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	len = rd32(&d[4]);

	if (!fb_range_ok(x.mta, len)) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	x.prog_total = len;
	x.prog_done  = 0;
	x.prog_pct   = -1;

	printk("Erasing flash at offset 0x%08x, size 0x%08x\r\n",
	       (unsigned)x.mta, (unsigned)len);
	bootctl_image_changed();

	if (!fb_erase(x.mta, len)) {
		err(XCP_ERR_GENERIC);
		return;
	}

	res(1);
}

static void commit(void)
{
	enum image_commit_result r;

	bootctl_guard(true);
	r = image_commit();
	bootctl_guard(false);

	switch (r) {
	case IMAGE_COMMIT_OK:
		/* the erased range can run past the last byte written */
		progress(x.prog_total - x.prog_done, true);
		bootctl_image_changed();
		res(1);
		break;
	case IMAGE_COMMIT_CRC:
	case IMAGE_COMMIT_VERIFY:
		printk("\r\nImage CRC mismatch\r\n");
		err(XCP_ERR_VERIFY);
		break;
	default:
		printk("\r\nCommit failed (%d)\r\n", (int)r);
		err(XCP_ERR_GENERIC);
		break;
	}
}

/* data bytes in a PROGRAM or PROGRAM_NEXT frame of a block of d[1] bytes */
static int frame_len(const uint8_t *d, uint8_t size)
{
	int n = (d[1] < XCP_MAX_DATA - 2) ? d[1] : XCP_MAX_DATA - 2;

	return (size < 2 || n + 2 > size) ? -1 : n;
}

static void block_end(void)
{
	x.block_left   = 0;
	x.block_last   = 0;
	x.block_first  = false;
	x.block_broken = false;
}

static void cmd_program(const uint8_t *d, uint8_t size)
{
	int n = frame_len(d, size);

	if (n < 0) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	if (!n) {
		commit();
		return;
	}

	if (!fb_write(x.mta, (uint32_t)n, &d[2])) {
		err(XCP_ERR_GENERIC);
		return;
	}

	x.mta += (uint32_t)n;
	progress((uint32_t)n, d[1] <= n);

	/* the block is answered after its last frame */
	if (d[1] > n) {
		x.block_left  = d[1] - n;
		x.block_last  = d[1];
		x.block_first = true;
		return;
	}

	res(1);
}

static void cmd_program_next(const uint8_t *d, uint8_t size)
{
	int n;

	if (x.block_broken) {
		return; /* already reported */
	}

	/* the frame just taken, received twice: CAN delivers a frame again
	 * when its last EOF bit was disturbed */
	if (size >= 2 && x.block_last && d[1] == x.block_last &&
	    d[1] != x.block_left) {
		return;
	}

	if (size < 2 || !x.block_left || d[1] != x.block_left) {
		x.cto[0]       = XCP_PID_ERR;
		x.cto[1]       = XCP_ERR_SEQUENCE;
		x.cto[2]       = x.block_left;
		x.cto_len      = 3;
		x.block_left   = 0;
		x.block_broken = true;
		return;
	}

	n = frame_len(d, size);
	if (n < 0 || !fb_write(x.mta, (uint32_t)n, &d[2])) {
		err((n < 0) ? XCP_ERR_OUT_OF_RANGE : XCP_ERR_GENERIC);
		x.block_left   = 0;
		x.block_broken = true;
		return;
	}

	x.mta += (uint32_t)n;
	x.block_left -= (uint8_t)n;
	x.block_last  = d[1];
	x.block_first = false;
	progress((uint32_t)n, !x.block_left);

	if (!x.block_left) {
		res(1);
	}
}

static void cmd_program_reset(void)
{
	printk("\r\nFlashing complete, resetting...\r\n");

	if (bootctl_start_requested()) {
		err(XCP_ERR_GENERIC);
		return;
	}

	res(1); /* reached only on the host */
}

static void cmd_build_checksum(const uint8_t *d, uint8_t size)
{
	uint32_t len, crc;
	int      ret;

	if (size < 8) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	len = rd32(&d[4]);

	if (!fb_range_ok(x.mta, len)) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	bootctl_guard(true);
	ret = image_crc_view(x.mta, len, &crc);
	bootctl_guard(false);

	if (ret) {
		err(XCP_ERR_GENERIC);
		return;
	}

	x.cto[1] = XCP_CHECKSUM_TYPE_CRC32;
	x.cto[2] = 0;
	x.cto[3] = 0;
	wr32(&x.cto[4], crc);
	res(8);

	x.mta += len;
}

/* GET_INFO page 0: FF 00, version, YYMM, protocol level */
static void cmd_get_info(const uint8_t *d, uint8_t size)
{
	if (size >= 3 && d[2]) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	x.cto[1] = 0;
	x.cto[2] = APP_VERSION_MAJOR;
	x.cto[3] = APP_VERSION_MINOR;
	x.cto[4] = APP_PATCHLEVEL;
	x.cto[5] = (uint8_t)RELEASE_YYMM;
	x.cto[6] = (uint8_t)(RELEASE_YYMM >> 8);
	x.cto[7] = XCP_PROTOCOL_LEVEL;
	res(8);
}

static void cmd_user(const uint8_t *d, uint8_t size)
{
	if (size < 2) {
		err(XCP_ERR_OUT_OF_RANGE);
		return;
	}

	switch (d[1]) {
	case XCP_USER_SET_TX_ID:
		if (size < 6) {
			err(XCP_ERR_OUT_OF_RANGE);
			return;
		}

		if (xcp_transport_set_tx_id(rd32(&d[2]))) {
			err(XCP_ERR_OUT_OF_RANGE);
			return;
		}

		res(1);
		break;
	case XCP_USER_GET_INFO:
		cmd_get_info(d, size);
		break;
	default:
		err(XCP_ERR_OUT_OF_RANGE);
		break;
	}
}

void xcp_recv_packet(const uint8_t *d, uint8_t size)
{
	if (size < 1 || size > XCP_MAX_DATA) {
		return;
	}

	x.cto_len = 0;

	if (d[0] == XCP_CMD_CONNECT) {
		xcp_connect();
	} else if (!x.connected) {
		return;
	} else if (d[0] == XCP_CMD_PROGRAM && size >= 2 && x.block_first &&
	           d[1] == x.block_last) {
		/* a block's first frame received twice */
		return;
	} else {
		if (d[0] != XCP_CMD_PROGRAM_NEXT) {
			block_end();
		}

		switch (d[0]) {
		case XCP_CMD_DISCONNECT:
			xcp_disconnect();
			break;
		case XCP_CMD_GET_STATUS:
			cmd_get_status();
			break;
		case XCP_CMD_SYNCH:
			cmd_synch();
			break;
		case XCP_CMD_SET_MTA:
			cmd_set_mta(d, size);
			break;
		case XCP_CMD_PROGRAM_START:
			cmd_program_start();
			break;
		case XCP_CMD_PROGRAM_CLEAR:
			cmd_program_clear(d, size);
			break;
		case XCP_CMD_PROGRAM:
			cmd_program(d, size);
			break;
		case XCP_CMD_PROGRAM_NEXT:
			cmd_program_next(d, size);
			break;
		case XCP_CMD_PROGRAM_RESET:
			cmd_program_reset();
			break;
		case XCP_CMD_BUILD_CHECKSUM:
			cmd_build_checksum(d, size);
			break;
		case XCP_CMD_USER_CMD:
			cmd_user(d, size);
			break;
		default:
			err(XCP_ERR_CMD_UNKNOWN);
			break;
		}
	}

	if (x.cto_len > 0) {
		xcp_transport_send(x.cto, x.cto_len);
	}
}

void xcp_boot_alive(void)
{
	uint8_t ev[3] = { XCP_PID_EV, XCP_EV_USER, XCP_EV_USER_BOOT_ALIVE };

	xcp_transport_send(ev, sizeof(ev));
}

void xcp_boot_start(void)
{
	uint8_t ev[3] = { XCP_PID_EV, XCP_EV_USER, XCP_EV_USER_BOOT_START };

	xcp_transport_send(ev, sizeof(ev));
}

void xcp_boot_hold(uint8_t reason)
{
	uint8_t ev[4] = { XCP_PID_EV, XCP_EV_USER, XCP_EV_USER_BOOT_HOLD,
	                  reason };

	xcp_transport_send(ev, sizeof(ev));
}

bool xcp_connected(void)
{
	return x.connected;
}
