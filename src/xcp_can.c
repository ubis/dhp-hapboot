/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * XCP on CAN: the node's boot CAN id, frames to and from xcp.c, and the
 * alive event while no host is connected.
 */

#include "xcp.h"

#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/printk.h>

#include "can.h"

/* bit 31: a 29-bit id, as SET_TX_ID takes it */
#define XCP_CAN_ID_EXT BIT(31)

static uint32_t g_last_rx;
static uint32_t g_last_alive;
static bool     g_up;

/* the low 24 bits of a CRC-32 over the UID, bootloader mode (bit 28) 0 */
static uint32_t node_id(void)
{
	uint8_t uid[16];
	ssize_t len;

	len = hwinfo_get_device_id(uid, sizeof(uid));
	if (len <= 0) {
		printk("Failed to get device UID\r\n");
		return 0;
	}

	return crc32_ieee(uid, len) & 0xFFFFFF;
}

int xcp_transport_init(void)
{
	uint32_t id = node_id();

	can_set_rx_id(XCP_CAN_ID_EXT | id);
	can_set_tx_id(XCP_CAN_ID_EXT | id);
	g_up = !can_init();

	printk("\r\n");
	printk("Address: %06X\r\n", (unsigned)id);
	printk("Sending boot init command...\r\n\r\n");

	g_last_alive = k_uptime_get_32();
	xcp_boot_alive();

	return (g_up) ? 0 : -ENODEV;
}

void xcp_transport_poll(void)
{
	uint8_t  pkt[XCP_MAX_DATA];
	uint32_t now;
	int      len;

	len = can_receive(pkt, sizeof(pkt));
	if (len > 0) {
		g_last_rx = k_uptime_get_32();
		xcp_recv_packet(pkt, len);
		return;
	}

	now = k_uptime_get_32();
	if (!xcp_connected() &&
	    now - g_last_alive >= CONFIG_HAPBOOT_INACTIVE_MS) {
		xcp_boot_alive();
		g_last_alive = now;
	}
}

void xcp_transport_send(const uint8_t *buffer, uint8_t size)
{
	can_transmit(buffer, size);
}

int xcp_transport_set_tx_id(uint32_t tx_id)
{
	uint32_t id = tx_id & ~XCP_CAN_ID_EXT;

	if (id >
	    ((tx_id & XCP_CAN_ID_EXT) ? CAN_EXT_ID_MASK : CAN_STD_ID_MASK)) {
		return -EINVAL;
	}

	can_set_tx_id(tx_id);
	return 0;
}

bool xcp_transport_up(void)
{
	return g_up;
}

uint32_t xcp_transport_last_rx(void)
{
	return g_last_rx;
}

void xcp_transport_stop(void)
{
	can_shutdown();
}
