/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "can.h"
#include "can_leds.h"

#include <zephyr/device.h>
#include <zephyr/drivers/can.h>

#define CAN_RX_QUEUE_SIZE 32

struct can_rx_entry {
	uint8_t data[CAN_MAX_DLEN];
	uint8_t len;
};

static char g_rx_queue_buf[CAN_RX_QUEUE_SIZE * sizeof(struct can_rx_entry)];
static struct k_msgq        g_rx_queue;
static uint32_t             g_tx_id, g_rx_id;
static const struct device *g_can_dev;
static int                  g_filter_id = -1;

static void can_rx_cb(const struct device *dev, struct can_frame *frame,
                      void *user_data)
{
	struct can_rx_entry entry;
	uint8_t             len = can_dlc_to_bytes(frame->dlc);

	if ((frame->flags & (CAN_FRAME_RTR | CAN_FRAME_FDF)) ||
	    len > sizeof(entry.data)) {
		return;
	}

	memcpy(entry.data, frame->data, len);
	entry.len = len;

	/* drop the frame if the queue is full */
	k_msgq_put(&g_rx_queue, &entry, K_NO_WAIT);
}

static struct k_sem g_tx_sem;

static void can_tx_cb(const struct device *dev, int error, void *user_data)
{
	k_sem_give(&g_tx_sem);
}

void can_set_rx_id(uint32_t rx_id)
{
	g_rx_id = rx_id;
}

void can_set_tx_id(uint32_t tx_id)
{
	g_tx_id = tx_id;
}

int can_transmit(const uint8_t *buffer, uint8_t size)
{
	struct can_frame frame;
	int              ret;

	if (!g_can_dev) {
		return -ENODEV;
	}

	if (size > CAN_MAX_DLEN) {
		return -EINVAL;
	}

	frame.flags = (g_tx_id & (1 << 31)) ? CAN_FRAME_IDE : 0;
	frame.id    = g_tx_id & CAN_EXT_ID_MASK;
	frame.dlc   = can_bytes_to_dlc(size);

	memcpy(frame.data, buffer, size);

	ret = can_send(g_can_dev, &frame, K_MSEC(500), can_tx_cb, NULL);
	if (ret) {
		printk("CAN send failed: %d\r\n", ret);
		return ret;
	}

	// wait for TX completion
	k_sem_take(&g_tx_sem, K_MSEC(500));
	can_activity_led_tx();

	return 0;
}

int can_receive(uint8_t *buffer, uint8_t size)
{
	struct can_rx_entry entry;

	if (k_msgq_get(&g_rx_queue, &entry, K_MSEC(5))) {
		return -ETIMEDOUT;
	}

	if (size < entry.len) {
		return -ENOSPC;
	}

	memcpy(buffer, entry.data, entry.len);
	can_activity_led_rx();
	return entry.len;
}

int can_init(void)
{
	struct can_timing timing;
	int               ret;

	k_msgq_init(&g_rx_queue, g_rx_queue_buf, sizeof(struct can_rx_entry),
	            CAN_RX_QUEUE_SIZE);
	k_sem_init(&g_tx_sem, 0, 1);

	g_can_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

	if (can_controller_prepare()) {
		printk("CAN controller unresponsive, skipping CAN init\r\n");
		g_can_dev = NULL;
		return -ENODEV;
	}

#if DT_PROP_OR(DT_CHOSEN(zephyr_canbus), zephyr_deferred_init, 0)
	ret = device_init(g_can_dev);
	if (ret && ret != -EALREADY) {
		printk("CAN device init failed: %d\r\n", ret);
		return ret;
	}
#endif

	if (!device_is_ready(g_can_dev)) {
		printk("CAN device not ready\r\n");
		return -ENODEV;
	}

	ret = can_calc_timing(g_can_dev, &timing, CONFIG_CAN_DEFAULT_BITRATE,
	                      0);
	if (ret < 0) {
		printk("Failed to calculate CAN timing: %d\r\n", ret);
		return ret;
	}

	ret = can_set_timing(g_can_dev, &timing);
	if (ret) {
		printk("Failed to set CAN timing: %d\r\n", ret);
		return ret;
	}

	ret = can_start(g_can_dev);
	if (ret) {
		printk("Failed to start CAN controller: %d\r\n", ret);
		return ret;
	}

	const struct can_filter filter = {
		.flags = (g_rx_id & (1 << 31)) ? CAN_FRAME_IDE : 0,
		.id    = g_rx_id & CAN_EXT_ID_MASK,
		.mask  = (g_rx_id & (1 << 31)) ? CAN_EXT_ID_MASK :
		                                 CAN_STD_ID_MASK,
	};

	g_filter_id = can_add_rx_filter(g_can_dev, can_rx_cb, NULL, &filter);
	if (g_filter_id < 0) {
		/* we could send but never hear a host */
		printk("Failed to set up CAN filter: %d\r\n", g_filter_id);
		return g_filter_id;
	}

	printk("CAN at %d bit/s initialized, ready!\r\n",
	       CONFIG_CAN_DEFAULT_BITRATE);

	return 0;
}

void can_shutdown(void)
{
	if (!g_can_dev) {
		return;
	}

	if (g_filter_id >= 0) {
		can_remove_rx_filter(g_can_dev, g_filter_id);
		g_filter_id = -1;
	}

	can_stop(g_can_dev);
}
