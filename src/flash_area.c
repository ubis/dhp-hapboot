/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The application partition, for flashbuf: the flash map for writing and
 * erasing, the memory map for reading.
 */

#include "flashbuf.h"

#include <string.h>
#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/sys/printk.h>
#include <zephyr/storage/flash_map.h>

#define FLASH_NODE DT_NODELABEL(flash0)
#define FLASH_ADDR DT_REG_ADDR(FLASH_NODE)
#define APP_OFFSET PARTITION_OFFSET(app_partition)
#define APP_SIZE   PARTITION_SIZE(app_partition)
#define APP_BASE   (FLASH_ADDR + APP_OFFSET)

#define WRITE_UNIT DT_PROP(FLASH_NODE, write_block_size)
#define ERASE_SIZE DT_PROP(FLASH_NODE, erase_block_size)

BUILD_ASSERT(FB_BLOCK_SIZE % WRITE_UNIT == 0,
             "write unit must divide the block");
BUILD_ASSERT(APP_OFFSET % ERASE_SIZE == 0,
             "app partition must start on a sector");
BUILD_ASSERT(APP_SIZE % ERASE_SIZE == 0, "app partition must end on a sector");
BUILD_ASSERT(APP_SIZE % FB_BLOCK_SIZE == 0,
             "app partition must hold whole blocks");

/* the application's file system is not ours to erase */
#if DT_NODE_EXISTS(DT_NODELABEL(lfs1_partition))
BUILD_ASSERT(PARTITION_OFFSET(app_partition) + APP_SIZE <=
                             PARTITION_OFFSET(lfs1_partition) ||
                     PARTITION_OFFSET(lfs1_partition) +
                                     PARTITION_SIZE(lfs1_partition) <=
                             PARTITION_OFFSET(app_partition),
             "app partition overlaps the application's lfs1 partition");
#endif

static const struct flash_area *g_fa;

static void drop_cached(uint32_t addr, uint32_t len)
{
#if defined(CONFIG_DCACHE)
	/* the H7 driver invalidates after an erase, not after a write */
	sys_cache_data_invd_range((void *)(uintptr_t)addr, len);
#else
	ARG_UNUSED(addr);
	ARG_UNUSED(len);
#endif
}

int app_flash_read(uint32_t addr, void *buf, uint32_t len)
{
	memcpy(buf, (const void *)(uintptr_t)addr, len);
	return 0;
}

int app_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
	int ret = flash_area_write(g_fa, addr - APP_BASE, buf, len);

	drop_cached(addr, len);
	return ret;
}

int app_flash_erase(uint32_t addr, uint32_t len)
{
	int ret = flash_area_erase(g_fa, addr - APP_BASE, len);

	drop_cached(addr, len);
	return ret;
}

static const struct fb_geometry g_geometry = {
	.base       = APP_BASE,
	.size       = APP_SIZE,
	.write_unit = WRITE_UNIT,
	.erase_size = ERASE_SIZE,
	.nor        = IS_ENABLED(CONFIG_SOC_RP2040),
};

int app_flash_init(void)
{
	int ret = flash_area_open(PARTITION_ID(app_partition), &g_fa);

	if (ret) {
		printk("Cannot open the app partition: %d\r\n", ret);
		return ret;
	}

	printk("App 0x%08x, %u KiB, write %u, erase %u bytes\r\n",
	       (unsigned)APP_BASE, (unsigned)(APP_SIZE / 1024),
	       (unsigned)WRITE_UNIT, (unsigned)ERASE_SIZE);

	fb_init(&g_geometry);
	return 0;
}
