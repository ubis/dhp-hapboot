/*
 *		      hapboot1, based on OpenBLT
 *
 *	@author		Jokubas M.
 *	@file		image.c
 *	@date		2026 11 28
 *
 *	SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "image.h"

static uint32_t get_le32(const uint8_t *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

// as_image: metadata read as zero, OpenBLT's checksum word at 0xEC as erased
static uint32_t crc32(const uint8_t *base, uint32_t len, int as_image)
{
	uint32_t crc = 0xFFFFFFFFu;
	uint32_t i;
	int bit;

	for (i = 0; i < len; i++) {
		uint8_t byte = base[i];

		if (as_image && i >= IMAGE_META_OFFSET &&
		    i < IMAGE_META_OFFSET + IMAGE_META_SIZE) {
			byte = 0;
		} else if (as_image && i >= IMAGE_CS_OFFSET &&
			   i < IMAGE_CS_OFFSET + 4) {
			byte = 0xFF;
		}

		crc ^= byte;
		for (bit = 0; bit < 8; bit++) {
			crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
		}
	}

	return ~crc;
}

uint32_t crc32_ieee(const uint8_t *p, uint32_t len)
{
	return crc32(p, len, 0);
}

enum image_status image_check(const uint8_t *base, uint32_t max_len)
{
	const uint8_t *meta = base + IMAGE_META_OFFSET;
	uint32_t magic = get_le32(meta);
	uint32_t len = get_le32(meta + 4);
	uint32_t crc = get_le32(meta + 8);
	uint32_t board = get_le32(meta + 12);

	// unstamped images may use these words too
	if (magic != IMAGE_META_MAGIC) {
		return IMAGE_LEGACY;
	}

	if (((board >> 16) & 0xFF) != IMAGE_META_FORMAT ||
	    len < IMAGE_CS_OFFSET + 4 || len > max_len) {
		return IMAGE_BAD;
	}

	if (crc32(base, len, 1) != crc) {
		return IMAGE_BAD;
	}

	return IMAGE_OK;
}
