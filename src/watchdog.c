/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "watchdog.h"

#include <zephyr/kernel.h>
#include <zephyr/drivers/watchdog.h>

static const struct device *g_wdt_dev;
static int                  g_channel_id;

int watchdog_init(void)
{
	struct wdt_timeout_cfg wdt_config;
	int                    ret;

	g_wdt_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_wdt));

	if (!device_is_ready(g_wdt_dev)) {
		printk("Device \"%s\" is not ready\r\n", g_wdt_dev->name);
		return -ENODEV;
	}

	wdt_config.window.min = 0;
	wdt_config.window.max = CONFIG_HAPBOOT_WDT_TIMEOUT_MS;
	wdt_config.callback   = NULL;
	wdt_config.flags      = WDT_FLAG_RESET_SOC;

	// install the timeout
	ret = wdt_install_timeout(g_wdt_dev, &wdt_config);
	if (ret < 0) {
		printk("Watchdog install failed: %d\r\n", ret);
		return ret;
	}

	g_channel_id = ret;

	// start the watchdog
	ret = wdt_setup(g_wdt_dev, 0);
	if (ret) {
		printk("Watchdog setup failed: %d\r\n", ret);
		return ret;
	}

	return 0;
}

void watchdog_feed(void)
{
	if (g_wdt_dev) {
		wdt_feed(g_wdt_dev, g_channel_id);
	}
}
