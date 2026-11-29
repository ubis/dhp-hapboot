/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/fatal.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/app_version.h>

#include "bootctl.h"
#include "can_leds.h"
#include "flashbuf.h"
#include "handover.h"
#include "retained.h"
#include "watchdog.h"
#include "xcp.h"

/* for the application, at 0x400 into the image (info_rom.ld); older builds
 * keep the magic and version somewhere in their rodata */
#define HAPBOOT_INFO_MAGIC 0xB007DA7Au

struct hapboot_info {
	uint32_t magic;
	uint8_t  major;
	uint8_t  minor;
	uint8_t  patch;
	uint8_t  reserved;
};

__attribute__((section(".hapboot_info"), used))
const struct hapboot_info hapboot_info = {
	.magic = HAPBOOT_INFO_MAGIC,
	.major = APP_VERSION_MAJOR,
	.minor = APP_VERSION_MINOR,
	.patch = APP_PATCHLEVEL,
};

static void print_early_info(void)
{
	const struct device *uart_dev;
	struct uart_config   config;
	int                  ret;

	uart_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

	ret = uart_config_get(uart_dev, &config);
	if (ret) {
		printk("Failed to get UART configuration\r\n");
		return;
	}

	printk("\r\ntty enabled %d,%dN%d\r\n", config.baudrate,
	       (config.data_bits == UART_CFG_DATA_BITS_8) ? 8 :
	       (config.data_bits == UART_CFG_DATA_BITS_7) ? 7 :
	       (config.data_bits == UART_CFG_DATA_BITS_6) ? 6 :
	                                                    5,
	       (config.stop_bits == UART_CFG_STOP_BITS_1) ? 1 : 2);

	printk("HAPBoot %u.%u.%u-git#%s (%s - %s)\r\n", APP_VERSION_MAJOR,
	       APP_VERSION_MINOR, APP_PATCHLEVEL, APP_HASH_VERSION, __DATE__,
	       __TIME__);
}

static void print_cpu_info(void)
{
	uint32_t clk;
	uint8_t  dev_id[16];
	ssize_t  id_len;
	uint64_t flash_sz = DT_REG_SIZE(DT_NODELABEL(flash0));

#if defined(CONFIG_SOC_SERIES_STM32H7X)
	printk("CPU:    STM32H7xxx ARMv7-M Cortex-M7\r\n");
#elif defined(CONFIG_SOC_SERIES_RP2040)
	printk("CPU:    RP2040 ARMv6-M Cortex-M0+ (%d cores)\r\n",
	       DT_CHILD_NUM(DT_PATH(cpus)));
#else
	printk("CPU:    Unknown\r\n");
#endif

	clk = sys_clock_hw_cycles_per_sec();
	printk("CLK:    %d MHz\r\n", clk / 1000000);

	printk("Flash:  %lld %s\r\n",
	       (flash_sz >= 1024 * 1024) ? flash_sz / (1024 * 1024) : flash_sz,
	       (flash_sz >= 1024 * 1024) ? "MiB" : "KiB");

	id_len = hwinfo_get_device_id(dev_id, sizeof(dev_id));
	if (id_len > 0) {
		printk("UID:    ");

		for (int i = 0; i < id_len; i++) {
			printk("%02X", dev_id[i]);
		}

		printk("\r\n");
	} else {
		printk("UID:    Unknown\r\n");
	}

	printk("\r\n");
}

/* a fault (a flash ECC error while reading the image, say) resets at once;
 * the guard word tells the next boot what happened */
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	ARG_UNUSED(reason);
	ARG_UNUSED(esf);

	sys_reboot(SYS_REBOOT_COLD);
	CODE_UNREACHABLE;
}

static void do_reset(void)
{
	sys_reboot(SYS_REBOOT_COLD);
}

static const struct bootctl_cfg g_bootcfg = {
	.autoboot_ms  = CONFIG_HAPBOOT_TIMEOUT_MS,
	.stay_ms      = CONFIG_HAPBOOT_STAY_MS,
	.idle_ms      = CONFIG_HAPBOOT_IDLE_MS,
	.can_down_ms  = CONFIG_HAPBOOT_CAN_DOWN_MS,
	.retry_ms     = CONFIG_HAPBOOT_RETRY_MS,
	.max_attempts = CONFIG_HAPBOOT_MAX_ATTEMPTS,
};

static void start_app(void)
{
	xcp_boot_start();
	handover_start_app();
}

static const struct bootctl_ops g_bootops = {
	.now_ms     = k_uptime_get_32,
	.ret_get    = retained_get,
	.ret_set    = retained_set,
	.connected  = xcp_connected,
	.can_up     = xcp_transport_up,
	.last_rx_ms = xcp_transport_last_rx,
	.notify     = xcp_boot_hold,
	.jump       = start_app,
	.reset      = do_reset,
};

int main(void)
{
	print_early_info();
	print_cpu_info();

	can_activity_leds_init();
	watchdog_init();
	retained_init();

	if (app_flash_init()) {
		printk("Flash init failed\r\n");
		/* the watchdog resets us */
		k_sleep(K_FOREVER);
	}

	xcp_init();
	xcp_transport_init();
	bootctl_init(&g_bootcfg, &g_bootops);

	while (1) {
		watchdog_feed();
		xcp_transport_poll();
		bootctl_task();
	}

	return 0;
}
