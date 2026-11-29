/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Buffered programming of the application partition.
 *
 * Writes collect in a 1 KB RAM block, programmed when the host moves to
 * another block. The first block (vectors and metadata) is programmed last,
 * at commit, so an interrupted flash never boots.
 *
 * A write unit that already holds the data is skipped, so the host may
 * resend without erasing; one that holds other data is refused, as an
 * STM32H7 flash word takes one write per erase. Units the host has only
 * partly written stay erased when it jumps back to resend.
 */

#include "flashbuf.h"

#include <string.h>
#include <zephyr/sys/printk.h>

#include "watchdog.h"

struct fb_block {
	uint32_t base;
	bool     valid;
	uint8_t  data[FB_BLOCK_SIZE];
	uint8_t  written[FB_BLOCK_SIZE / 8]; /* bytes the host has sent */
};

static const struct fb_geometry *geo;
static struct fb_block           boot_blk, gen_blk;
static uint8_t                   scratch[FB_BLOCK_SIZE];
static bool                      committed;

static void forget_all(void)
{
	boot_blk.valid = false;
	gen_blk.valid  = false;
	committed      = false;
}

void fb_init(const struct fb_geometry *geom)
{
	geo = geom;
	forget_all();
}

const struct fb_geometry *fb_geometry(void)
{
	return geo;
}

void fb_session_reset(void)
{
	forget_all();
}

/* new data or an erase after a commit starts another image */
static void drop_commit(void)
{
	committed = false;
}

bool fb_range_ok(uint32_t addr, uint32_t len)
{
	if (!len || addr < geo->base) {
		return false;
	}

	uint32_t off = addr - geo->base;

	return off < geo->size && len <= geo->size - off;
}

static bool all_erased(const uint8_t *p, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		if (p[i] != 0xFF) {
			return false;
		}
	}

	return true;
}

static bool nor_ok(const uint8_t *flash, const uint8_t *want, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		if ((flash[i] & want[i]) != want[i]) {
			return false;
		}
	}

	return true;
}

/* how much of [off, off + len) the host has written: 0 none, 1 some, 2 all */
static int written_state(const struct fb_block *b, uint32_t off, uint32_t len)
{
	uint32_t n = 0;

	for (uint32_t i = off; i < off + len; i++) {
		n += (b->written[i / 8] >> (i % 8)) & 1;
	}

	return (!n) ? 0 : ((n == len) ? 2 : 1);
}

static bool program_block(struct fb_block *b, bool partial_ok)
{
	const uint32_t w   = geo->write_unit;
	int32_t        run = -1;

	if (app_flash_read(b->base, scratch, FB_BLOCK_SIZE)) {
		return false;
	}

	for (uint32_t i = 0; i <= FB_BLOCK_SIZE; i += w) {
		bool want = false;

		if (i < FB_BLOCK_SIZE) {
			const uint8_t *f      = &scratch[i];
			const uint8_t *d      = &b->data[i];
			int            ws     = written_state(b, i, w);
			bool           equal  = !memcmp(f, d, w);
			bool           erased = all_erased(f, w);

			if (!ws || (ws == 1 && !partial_ok)) {
				/* nothing new, or the host will send the
				 * rest later: leave it */
				want = false;
				memcpy(&b->data[i], f, w);
			} else if (equal) {
				/* on NOR, run on through erased bytes rather
				 * than split one write into many */
				want = geo->nor && erased && run >= 0;
			} else if (erased || (geo->nor && nor_ok(f, d, w))) {
				want = true;
			} else {
				printk("Flash conflict at 0x%08x\r\n",
				       (unsigned)(b->base + i));
				return false;
			}
		}

		if (want) {
			if (run < 0) {
				run = (int32_t)i;
			}
		} else if (run >= 0) {
			watchdog_feed();

			if (app_flash_write(b->base + (uint32_t)run,
			                    &b->data[run], i - (uint32_t)run)) {
				printk("Flash write failed at 0x%08x\r\n",
				       (unsigned)(b->base + (uint32_t)run));
				return false;
			}

			run = -1;
		}
	}

	/* read back: what is in flash now must be what we meant */
	if (app_flash_read(b->base, scratch, FB_BLOCK_SIZE) ||
	    memcmp(scratch, b->data, FB_BLOCK_SIZE)) {
		printk("Flash verify failed at 0x%08x\r\n", (unsigned)b->base);
		return false;
	}

	return true;
}

static bool load_block(struct fb_block *b, uint32_t base)
{
	if (app_flash_read(base, b->data, FB_BLOCK_SIZE)) {
		return false;
	}

	memset(b->written, 0, sizeof(b->written));
	b->base  = base;
	b->valid = true;
	return true;
}

bool fb_write(uint32_t addr, uint32_t len, const uint8_t *data)
{
	if (!fb_range_ok(addr, len)) {
		return false;
	}

	drop_commit();

	while (len > 0) {
		uint32_t blk_base = addr - ((addr - geo->base) % FB_BLOCK_SIZE);
		struct fb_block *b =
		        (blk_base == geo->base) ? &boot_blk : &gen_blk;
		uint32_t n;

		if (b->valid && b->base != blk_base) {
			/* moving to another generic block; going back means
			 * the host is resending */
			if (!program_block(b, blk_base > b->base)) {
				return false;
			}

			b->valid = false;
		}

		if (!b->valid && !load_block(b, blk_base)) {
			return false;
		}

		n = blk_base + FB_BLOCK_SIZE - addr;
		if (n > len) {
			n = len;
		}

		memcpy(&b->data[addr - blk_base], data, n);

		for (uint32_t i = addr - blk_base; i < addr - blk_base + n;
		     i++) {
			b->written[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		addr += n;
		data += n;
		len -= n;
	}

	return true;
}

static bool overlaps(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen)
{
	return a < b + blen && b < a + alen;
}

bool fb_erase(uint32_t addr, uint32_t len)
{
	uint32_t first, last;

	if (!fb_range_ok(addr, len)) {
		return false;
	}

	drop_commit();

	/* sectors are aligned to erase_size from the partition start */
	first = addr - ((addr - geo->base) % geo->erase_size);
	last  = (addr + len - 1) -
	        ((addr + len - 1 - geo->base) % geo->erase_size);

	for (uint32_t s = first;; s += geo->erase_size) {
		watchdog_feed();

		if (app_flash_erase(s, geo->erase_size)) {
			printk("Flash erase failed at 0x%08x\r\n", (unsigned)s);
			return false;
		}

		if (s == last) {
			break;
		}
	}

	/* a pending block over erased flash is stale: drop it, or it would
	 * be programmed back later */
	uint32_t span = last + geo->erase_size - first;

	if (boot_blk.valid &&
	    overlaps(boot_blk.base, FB_BLOCK_SIZE, first, span)) {
		boot_blk.valid = false;
	}

	if (gen_blk.valid &&
	    overlaps(gen_blk.base, FB_BLOCK_SIZE, first, span)) {
		gen_blk.valid = false;
	}

	return true;
}

static void overlay(uint32_t addr, uint8_t *buf, uint32_t len,
                    uint32_t src_addr, const uint8_t *src, uint32_t src_len)
{
	uint32_t lo = (addr > src_addr) ? addr : src_addr;
	uint32_t hi = (addr + len < src_addr + src_len) ? addr + len :
	                                                  src_addr + src_len;

	if (lo < hi) {
		memcpy(&buf[lo - addr], &src[lo - src_addr], hi - lo);
	}
}

int fb_read_flash(uint32_t addr, void *buf, uint32_t len)
{
	if (!fb_range_ok(addr, len)) {
		return -1;
	}

	return app_flash_read(addr, buf, len);
}

int fb_read_view(uint32_t addr, void *buf, uint32_t len)
{
	int ret = fb_read_flash(addr, buf, len);

	if (ret) {
		return ret;
	}

	if (gen_blk.valid) {
		overlay(addr, buf, len, gen_blk.base, gen_blk.data,
		        FB_BLOCK_SIZE);
	}

	if (boot_blk.valid) {
		overlay(addr, buf, len, boot_blk.base, boot_blk.data,
		        FB_BLOCK_SIZE);
	}

	return 0;
}

bool fb_boot_pending(void)
{
	return boot_blk.valid;
}

const uint8_t *fb_boot_data(void)
{
	return boot_blk.data;
}

bool fb_program_pending_generic(void)
{
	if (!gen_blk.valid) {
		return true;
	}

	if (!program_block(&gen_blk, true)) {
		return false;
	}

	gen_blk.valid = false;
	return true;
}

bool fb_program_boot(void)
{
	if (!boot_blk.valid) {
		return false;
	}

	if (!program_block(&boot_blk, true)) {
		return false;
	}

	boot_blk.valid = false;
	return true;
}

void fb_set_committed(void)
{
	committed = true;
}

bool fb_committed(void)
{
	return committed;
}
