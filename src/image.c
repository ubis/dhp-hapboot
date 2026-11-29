/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Application image metadata (image.h): checked at commit and at every
 * boot.
 */

#include "image.h"

#include <string.h>
#include <zephyr/sys/crc.h>

#include "flashbuf.h"
#include "watchdog.h"

#define HDR_LEN 0x30 /* vectors 0-11: enough for SP, reset and metadata */

typedef int (*read_fn)(uint32_t addr, void *buf, uint32_t len);

/* CRC over [base, base + len) with the metadata words read as zero */
static int image_crc(read_fn rd, uint32_t base, uint32_t len, uint32_t *out)
{
	static uint8_t chunk[256];
	uint32_t       crc = 0;

	for (uint32_t off = 0; off < len;) {
		uint32_t n =
		        (len - off < sizeof(chunk)) ? len - off : sizeof(chunk);

		if (rd(base + off, chunk, n)) {
			return -1;
		}

		for (uint32_t i = 0; i < n; i++) {
			uint32_t at = off + i;

			if (at >= HAPBOOT_META_OFFSET &&
			    at < HAPBOOT_META_OFFSET + HAPBOOT_META_SIZE) {
				chunk[i] = 0;
			}
		}

		crc = crc32_ieee_update(crc, chunk, n);
		off += n;
		if (!(off & 0xFFFF)) {
			watchdog_feed();
		}
	}

	*out = crc;
	return 0;
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static void meta_get(const uint8_t *hdr, struct hapboot_meta *m)
{
	m->magic = rd32(&hdr[HAPBOOT_META_OFFSET + 0]);
	m->len   = rd32(&hdr[HAPBOOT_META_OFFSET + 4]);
	m->crc   = rd32(&hdr[HAPBOOT_META_OFFSET + 8]);
	m->board = rd32(&hdr[HAPBOOT_META_OFFSET + 12]);
}

/* the initial stack pointer and reset vector must at least be plausible */
static bool vectors_sane(const uint8_t *hdr, uint32_t base, uint32_t len)
{
	uint32_t sp = rd32(&hdr[0]);
	uint32_t pc = rd32(&hdr[4]);

	if (!sp || sp == 0xFFFFFFFF || (sp & 3)) {
		return false;
	}

	if (!(pc & 1)) {
		return false; /* not Thumb */
	}

	pc &= ~1u;
	return pc >= base + HDR_LEN && pc < base + len;
}

enum image_status image_check(struct image_info *out)
{
	const struct fb_geometry *geo  = fb_geometry();
	struct image_info         info = { 0 };
	uint8_t                   hdr[HDR_LEN];
	struct hapboot_meta       m;
	uint32_t                  crc;

	if (fb_read_flash(geo->base, hdr, sizeof(hdr))) {
		info.status = IMAGE_BAD_FORMAT;
		goto out;
	}

	meta_get(hdr, &m);

	if (m.magic != HAPBOOT_META_MAGIC) {
		bool erased = true;

		for (size_t i = 0; i < 8; i++) {
			erased &= hdr[i] == 0xFF;
		}

		info.status = (erased) ? IMAGE_NONE : IMAGE_BAD_FORMAT;

		goto out;
	}

	info.len   = m.len;
	info.crc   = m.crc;
	info.flags = HAPBOOT_META_FLAGS(m.board);

	if (HAPBOOT_META_FMT(m.board) != HAPBOOT_META_FORMAT ||
	    m.len < HDR_LEN || m.len > geo->size ||
	    !vectors_sane(hdr, geo->base, m.len)) {
		info.status = IMAGE_BAD_FORMAT;
		goto out;
	}

	if (image_crc(fb_read_flash, geo->base, m.len, &crc) || crc != m.crc) {
		info.status = IMAGE_BAD_CRC;
		goto out;
	}

	info.status = IMAGE_OK;

out:
	if (out) {
		*out = info;
	}

	return info.status;
}

enum image_commit_result image_commit(void)
{
	const struct fb_geometry *geo = fb_geometry();
	struct hapboot_meta       m;
	const uint8_t            *boot;
	uint32_t                  crc;

	/* a repeated commit whose first ACK was lost */
	if (!fb_boot_pending() && fb_committed() &&
	    image_bootable(image_check(NULL))) {
		return IMAGE_COMMIT_OK;
	}

	if (!fb_boot_pending()) {
		return IMAGE_COMMIT_NO_IMAGE;
	}

	/* everything but the first block goes to flash first */
	if (!fb_program_pending_generic()) {
		return IMAGE_COMMIT_FLASH;
	}

	boot = fb_boot_data();
	meta_get(boot, &m);

	if (m.magic != HAPBOOT_META_MAGIC ||
	    HAPBOOT_META_FMT(m.board) != HAPBOOT_META_FORMAT ||
	    m.len < HDR_LEN || m.len > geo->size ||
	    !vectors_sane(boot, geo->base, m.len)) {
		return IMAGE_COMMIT_FORMAT;
	}

	if (image_crc(fb_read_view, geo->base, m.len, &crc) || crc != m.crc) {
		return IMAGE_COMMIT_CRC;
	}

	/* the first block last: from here on the image boots */
	if (!fb_program_boot()) {
		return IMAGE_COMMIT_FLASH;
	}

	fb_set_committed();
	return (image_bootable(image_check(NULL))) ? IMAGE_COMMIT_OK :
	                                             IMAGE_COMMIT_VERIFY;
}

int image_crc_view(uint32_t addr, uint32_t len, uint32_t *crc)
{
	static uint8_t chunk[256];
	uint32_t       c = 0;

	if (!fb_range_ok(addr, len)) {
		return -1;
	}

	for (uint32_t off = 0; off < len;) {
		uint32_t n =
		        (len - off < sizeof(chunk)) ? len - off : sizeof(chunk);

		if (fb_read_view(addr + off, chunk, n)) {
			return -1;
		}

		c = crc32_ieee_update(c, chunk, n);
		off += n;
		if (!(off & 0xFFFF)) {
			watchdog_feed();
		}
	}

	*crc = c;
	return 0;
}
