/*
 *		      hapboot1, based on OpenBLT
 *
 *	@author		Jokubas M.
 *	@file		image.h
 *	@date		2026 11 28
 *
 *	SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Image metadata in vector words 7-10.
 */

#ifndef IMAGE_H
#define IMAGE_H

#include <stdint.h>

#define IMAGE_META_OFFSET	0x1C
#define IMAGE_META_SIZE		16
#define IMAGE_META_MAGIC	0x31494248u /* "HBI1" */
#define IMAGE_META_FORMAT	1
#define IMAGE_CS_OFFSET		0xEC

enum image_status {
	/* no HBI1 magic: OpenBLT's vector checksum decides */
	IMAGE_LEGACY,
	IMAGE_OK,
	/* bad format, length or CRC */
	IMAGE_BAD,
};

/* the board word is left to the host */
enum image_status image_check(const uint8_t *base, uint32_t max_len);

/* as zlib.crc32 */
uint32_t crc32_ieee(const uint8_t *p, uint32_t len);

#endif
