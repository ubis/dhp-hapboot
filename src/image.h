/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAPBOOT_IMAGE_H
#define HAPBOOT_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Image metadata: four words in the vector table's reserved entries 7-10,
 * stamped by the application's build. The CRC-32 (zlib) runs over
 * [start, start + len) with the metadata read as zero; bytes the image does
 * not cover are erased flash (0xFF). The application depends on these
 * values.
 */
#define HAPBOOT_META_OFFSET 0x1C
#define HAPBOOT_META_SIZE   16
#define HAPBOOT_META_MAGIC  0x31494248u /* "HBI1" */
#define HAPBOOT_META_FORMAT 1

/* board word: type | model << 8 | format << 16 | flags << 24 */
#define HAPBOOT_META_FMT(w)   ((uint8_t)((w) >> 16))
#define HAPBOOT_META_FLAGS(w) ((uint8_t)((w) >> 24))

/* the application confirms healthy boots (HAPBOOT_STATE_CONFIRMED) */
#define HAPBOOT_FLAG_CONFIRMS 0x01
/* 0x02: reserved */

struct hapboot_meta {
	uint32_t magic;
	uint32_t len;
	uint32_t crc;
	uint32_t board;
};

enum image_status {
	IMAGE_NONE = 0, /* erased, nothing to boot */
	IMAGE_OK   = 1,
	/* 2, 3: reserved */
	IMAGE_BAD_CRC    = 4,
	IMAGE_BAD_FORMAT = 6,
	IMAGE_FAULT      = 7, /* reading the image faulted (set by bootctl) */
};

enum image_commit_result {
	IMAGE_COMMIT_OK = 0,
	IMAGE_COMMIT_NO_IMAGE, /* the first block was never written */
	IMAGE_COMMIT_FORMAT,   /* no valid metadata */
	IMAGE_COMMIT_CRC,      /* stamped CRC does not match the data */
	IMAGE_COMMIT_FLASH,    /* programming failed */
	IMAGE_COMMIT_VERIFY,   /* the committed image does not check out */
};

struct image_info {
	enum image_status status;
	uint32_t          len;
	uint32_t          crc;
	uint8_t           flags;
};

static inline bool image_bootable(enum image_status st)
{
	return st == IMAGE_OK;
}

/* check what is in flash now (no pending data) */
enum image_status image_check(struct image_info *out);

/* finish a programming session: check the metadata and the CRC, then
 * program the first block last */
enum image_commit_result image_commit(void);

/* CRC-32 of [addr, addr + len) as the host will see it (BUILD_CHECKSUM) */
int image_crc_view(uint32_t addr, uint32_t len, uint32_t *crc);

#endif /* HAPBOOT_IMAGE_H */
