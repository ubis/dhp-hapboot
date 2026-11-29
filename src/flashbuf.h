/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_FLASHBUF_H
#define HAPBOOT_FLASHBUF_H

#include <stdbool.h>
#include <stdint.h>

/* RAM write block: data collects here and is programmed when the host moves
 * to the next block. The first block of the application (its vector table
 * and metadata) stays in RAM until the image is committed. */
#define FB_BLOCK_SIZE 1024

struct fb_geometry {
	uint32_t base;       /* absolute start of the application partition */
	uint32_t size;       /* its size */
	uint32_t write_unit; /* smallest programmable unit */
	uint32_t erase_size; /* erase sector, sectors are aligned to it */
	bool     nor;        /* bits can be programmed 1->0 again (QSPI NOR) */
};

void                      fb_init(const struct fb_geometry *geom);
const struct fb_geometry *fb_geometry(void);

/* the application partition itself: flash_area.c */
int app_flash_init(void);
int app_flash_read(uint32_t addr, void *buf, uint32_t len);
int app_flash_write(uint32_t addr, const void *buf, uint32_t len);
int app_flash_erase(uint32_t addr, uint32_t len);

/* forget everything buffered: a new host session */
void fb_session_reset(void);

bool fb_range_ok(uint32_t addr, uint32_t len);

bool fb_erase(uint32_t addr, uint32_t len);
bool fb_write(uint32_t addr, uint32_t len, const uint8_t *data);

/* flash as the host will see it once committed: pending blocks overlaid */
int fb_read_view(uint32_t addr, void *buf, uint32_t len);
int fb_read_flash(uint32_t addr, void *buf, uint32_t len);

/* commit support (image.c) */
bool           fb_boot_pending(void);
const uint8_t *fb_boot_data(void);
bool           fb_program_pending_generic(void);
bool           fb_program_boot(void);
void           fb_set_committed(void);
bool           fb_committed(void); /* an image was committed this session */

#endif /* HAPBOOT_FLASHBUF_H */
