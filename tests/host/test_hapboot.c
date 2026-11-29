/*
 * Copyright (c) 2026 Jokubas M.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Host tests for the portable hapboot modules. Build and run:
 *   make -C tests/host        (all)
 *   tests/host/build/test_hapboot <name>...
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bootctl.h"
#include "flashbuf.h"
#include "image.h"
#include "sim.h"
#include "xcp.h"

#include <zephyr/sys/crc.h>

extern int test_verbose;
bool       dev_reset_requested(void);

static const char *cur_test;
static int         failures;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("FAIL %s: %s:%d: %s\n", cur_test, __FILE__, \
			       __LINE__, #cond); \
			failures++; \
			return; \
		} \
	} while (0)

/* ---------------------------------------------------------------- images */

static uint8_t img_a[48 * 1024 + 100];
static uint8_t img_b[40 * 1024 + 6];

static void make_image(uint8_t *img, uint32_t len, uint32_t base, unsigned seed)
{
	uint32_t s = seed;

	for (uint32_t i = 0; i < len; i++) {
		s      = s * 1664525u + 1013904223u;
		img[i] = (uint8_t)(s >> 24);
	}
	/* vector table: SP, reset handler inside the image, reserved 7-10 zero */
	uint32_t sp = 0x24020000, pc = (base + 0x400) | 1;

	memcpy(&img[0], &sp, 4);
	memcpy(&img[4], &pc, 4);
	memset(&img[HAPBOOT_META_OFFSET], 0, HAPBOOT_META_SIZE);
}

#define HAPBOOT_META_BOARD(type, model, flags) \
	((uint32_t)(type) | ((uint32_t)(model) << 8) | \
	 ((uint32_t)HAPBOOT_META_FORMAT << 16) | ((uint32_t)(flags) << 24))

static void stamp(uint8_t *img, uint32_t len, uint8_t type, uint8_t model,
                  uint8_t flags)
{
	struct hapboot_meta m;
	uint8_t             save[HAPBOOT_META_SIZE];

	memset(&img[HAPBOOT_META_OFFSET], 0, HAPBOOT_META_SIZE);
	m.magic = HAPBOOT_META_MAGIC;
	m.len   = len;
	m.crc   = crc32_ieee_update(0, img, len);
	m.board = HAPBOOT_META_BOARD(type, model, flags);
	memcpy(save, &m, sizeof(m));
	memcpy(&img[HAPBOOT_META_OFFSET], save, sizeof(save));
}

static bool flash_holds(const uint8_t *img, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		if (i >= HAPBOOT_META_OFFSET &&
		    i < HAPBOOT_META_OFFSET + HAPBOOT_META_SIZE) {
			continue;
		}
		if (sim.mem[i] != img[i]) {
			return false;
		}
	}
	return true;
}

/* ------------------------------------------------------------------ link */

struct link {
	unsigned drop_tx; /* per mille, host -> device */
	unsigned drop_rx; /* device -> host */
	unsigned dup;     /* host -> device delivered twice */
	unsigned seed;
} lk;

static unsigned lrand(void)
{
	lk.seed = lk.seed * 1103515245u + 12345u;
	return (lk.seed >> 16) % 1000;
}

static void put32(uint8_t *p, uint32_t v)
{
	memcpy(p, &v, 4);
}

static uint32_t get32(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, 4);
	return v;
}

/* send over the lossy link; the device's replies land in reply[] */
static uint8_t reply[64][8];
static uint8_t reply_len[64];
static int     nreply;

static void link_send(const uint8_t *f, uint8_t n)
{
	int copies = 1;

	if (lrand() < lk.drop_tx) {
		copies = 0;
	} else if (lrand() < lk.dup) {
		copies = 2;
	}
	for (int c = 0; c < copies; c++) {
		host_send(f, n);
	}

	uint8_t r[8], rl;

	while (host_recv(r, &rl)) {
		if (lrand() < lk.drop_rx || nreply >= 64) {
			continue;
		}
		memcpy(reply[nreply], r, 8);
		reply_len[nreply++] = rl;
	}
}

/* a request/response command with retries, like canway's boot path */
static bool cmd(const uint8_t *f, uint8_t n, uint8_t *resp)
{
	for (int attempt = 0; attempt < 20; attempt++) {
		nreply = 0;
		link_send(f, n);
		if (nreply > 0) {
			memcpy(resp, reply[nreply - 1], 8);
			return true;
		}
	}
	return false;
}

static bool cmd_ok(const uint8_t *f, uint8_t n)
{
	uint8_t r[8];

	return cmd(f, n, r) && r[0] == XCP_PID_RES;
}

static bool h_connect(void)
{
	uint8_t f[] = { XCP_CMD_CONNECT, 0 };

	return cmd_ok(f, 2);
}

static bool h_set_mta(uint32_t a)
{
	uint8_t f[8] = { XCP_CMD_SET_MTA };

	put32(&f[4], a);
	return cmd_ok(f, 8);
}

static bool h_clear(uint32_t a, uint32_t len)
{
	uint8_t f[8] = { XCP_CMD_PROGRAM_CLEAR };

	if (!h_set_mta(a)) {
		return false;
	}
	put32(&f[4], len);
	return cmd_ok(f, 8);
}

static int h_commit(void)
{
	uint8_t f[2] = { XCP_CMD_PROGRAM, 0 }, r[8];

	if (!cmd(f, 2, r)) {
		return -1;
	}
	return r[0] == XCP_PID_RES ? 0 : r[1];
}

/* BUILD_CHECKSUM moves the MTA, so a retry starts again from SET_MTA */
static bool h_crc(uint32_t a, uint32_t len, uint32_t *crc)
{
	uint8_t f[8] = { XCP_CMD_BUILD_CHECKSUM };

	put32(&f[4], len);
	for (int attempt = 0; attempt < 20; attempt++) {
		if (!h_set_mta(a)) {
			return false;
		}
		nreply = 0;
		link_send(f, 8);
		/* the first reply: a duplicated BUILD_CHECKSUM answers again
		 * for the range after it */
		if (nreply > 0) {
			if (reply[0][0] != XCP_PID_RES) {
				return false;
			}
			*crc = get32(&reply[0][4]);
			return true;
		}
	}
	return false;
}

static void h_reset_app(void)
{
	uint8_t f[1] = { XCP_CMD_PROGRAM_RESET };

	nreply = 0;
	link_send(f, 1);
}

/* PROGRAM per 6-byte chunk, cut at 512-byte boundaries, with SET_MTA and
 * resend on a lost reply */
static bool write_single_ack_from(const uint8_t *img, uint32_t len,
                                  uint32_t base, bool anchor)
{
	uint8_t f[8];

	if (anchor && !h_set_mta(base)) {
		return false;
	}
	for (uint32_t off = 0; off < len;) {
		uint32_t end = off + 6 < len ? off + 6 : len;
		uint32_t bnd = ((base + off) / 512 + 1) * 512 - base;

		if (end > bnd) {
			end = bnd;
		}
		f[0] = XCP_CMD_PROGRAM;
		f[1] = (uint8_t)(end - off);
		memcpy(&f[2], &img[off], end - off);

		bool ok = false;

		for (int attempt = 0; attempt < 20 && !ok; attempt++) {
			if (attempt > 0 && !h_set_mta(base + off)) {
				continue;
			}
			nreply = 0;
			link_send(f, (uint8_t)(2 + end - off));
			ok = nreply > 0 && reply[nreply - 1][0] == XCP_PID_RES;
		}
		if (!ok) {
			return false;
		}
		off = end;
	}
	return true;
}

static bool write_single_ack(const uint8_t *img, uint32_t len, uint32_t base)
{
	return write_single_ack_from(img, len, base, true);
}

/* XCP master block mode in 128-byte blocks, as canway sends it: go on from the bytes due after ERR_SEQUENCE, send the block
 * again when no answer comes or 0 are due (its first frame was lost) */
static bool write_block(const uint8_t *img, uint32_t len, uint32_t base)
{
	uint32_t pos    = 0;
	int      rounds = 0;

	while (pos < len) {
		uint32_t blk = 128 - (pos % 128);
		uint8_t  f[8];
		uint32_t at, left;

		if (blk > len - pos) {
			blk = len - pos;
		}
		if (++rounds > 20000 || !h_set_mta(base + pos)) {
			return false;
		}
		nreply = 0;
		at     = pos;
		left   = blk;
		while (left > 0) {
			uint32_t n = left < 6 ? left : 6;

			f[0] = at == pos ? XCP_CMD_PROGRAM :
			                   XCP_CMD_PROGRAM_NEXT;
			f[1] = (uint8_t)left;
			memcpy(&f[2], &img[at], n);
			link_send(f, (uint8_t)(2 + n));
			at += n;
			left -= n;
		}
		for (int i = 0; i < nreply; i++) {
			if (reply[i][0] == XCP_PID_RES) {
				pos += blk;
				break;
			}
			if (reply_len[i] == 3 && reply[i][0] == XCP_PID_ERR &&
			    reply[i][1] == XCP_ERR_SEQUENCE &&
			    reply[i][2] > 0 && reply[i][2] <= blk) {
				pos += blk - reply[i][2];
				break;
			}
		}
	}
	return true;
}

enum mode {
	SINGLE_ACK,
	BLOCK
};

/* the whole canway sequence; returns 0 or the commit's XCP error */
static int flash_image(const uint8_t *img, uint32_t len, enum mode mode)
{
	uint32_t base = sim.base, crc;

	if (!h_connect() || !h_clear(base, len)) {
		return -1;
	}
	if (!(mode == BLOCK ? write_block : write_single_ack)(img, len, base)) {
		return -2;
	}
	if (mode == BLOCK) {
		/* verify before commit: BUILD_CHECKSUM sees the pending data */
		if (!h_crc(base, len, &crc) ||
		    crc != crc32_ieee_update(0, img, len)) {
			return -3;
		}
	}
	int r = h_commit();

	if (r != 0) {
		return r;
	}
	/* after commit too */
	if (!h_crc(base, len, &crc) || crc != crc32_ieee_update(0, img, len)) {
		return -4;
	}
	/* PROGRAM_RESET starts it */
	dev.jumped = false;
	for (int attempt = 0; attempt < 20 && !dev.jumped; attempt++) {
		h_reset_app();
	}
	return dev.jumped ? 0 : -6;
}

extern bool sim_can_up;

static void setup(enum sim_geom g)
{
	sim_can_up = true;
	sim_flash_setup(g);
	memset(&lk, 0, sizeof(lk));
	lk.seed = 7;
	make_image(img_a, sizeof(img_a), sim.base, 1);
	make_image(img_b, sizeof(img_b), sim.base, 2);
	stamp(img_a, sizeof(img_a), 6, 1, 0);
	stamp(img_b, sizeof(img_b), 6, 1, 0);
	dev_power_on();
}

/* ----------------------------------------------------------------- tests */

static void test_crc32(void)
{
	CHECK(crc32_ieee_update(0, (const uint8_t *)"123456789", 9) ==
	      0xCBF43926);
	CHECK(crc32_ieee_update(
	              crc32_ieee_update(0, (const uint8_t *)"1234", 4),
	              (const uint8_t *)"56789", 5) == 0xCBF43926);
}

static void flash_and_boot(enum sim_geom g, enum mode m)
{
	setup(g);
	CHECK(flash_image(img_a, sizeof(img_a), m) == 0);
	CHECK(flash_holds(img_a, sizeof(img_a)));
	CHECK(sim.violations == 0 && sim.out_of_range == 0);

	struct image_info info;

	CHECK(image_check(&info) == IMAGE_OK);
	CHECK(info.len == sizeof(img_a));

	dev_reset();
	CHECK(dev_run(6000));
}

static void test_single_ack_h7(void)
{
	flash_and_boot(GEOM_H7, SINGLE_ACK);
}

static void test_single_ack_nor(void)
{
	flash_and_boot(GEOM_NOR, SINGLE_ACK);
}

static void test_block_h7(void)
{
	flash_and_boot(GEOM_H7, BLOCK);
}

static void test_block_nor(void)
{
	flash_and_boot(GEOM_NOR, BLOCK);
}

static void lossy(enum sim_geom g, enum mode m)
{
	setup(g);
	lk.drop_tx = getenv("DROP_TX") ? atoi(getenv("DROP_TX")) : 30; /* 3 % */
	lk.drop_rx = getenv("DROP_RX") ? atoi(getenv("DROP_RX")) : 30;
	lk.dup     = getenv("DUP") ? atoi(getenv("DUP")) : 20;
	CHECK(flash_image(img_b, sizeof(img_b), m) == 0);
	CHECK(flash_holds(img_b, sizeof(img_b)));
	CHECK(sim.violations == 0);
	CHECK(image_check(NULL) == IMAGE_OK);
}

static void test_block_lossy_h7(void)
{
	lossy(GEOM_H7, BLOCK);
}

static void test_block_lossy_nor(void)
{
	lossy(GEOM_NOR, BLOCK);
}

/* the old protocol survives loss but not duplicates (see
 * test_unverified_self_image_never_boots) */
static void lossy_nodup(enum sim_geom g, enum mode m)
{
	setup(g);
	lk.drop_tx = 30;
	lk.drop_rx = 30;
	CHECK(flash_image(img_b, sizeof(img_b), m) == 0);
	CHECK(flash_holds(img_b, sizeof(img_b)));
	CHECK(sim.violations == 0);
}

static void test_single_ack_lossy_h7(void)
{
	lossy_nodup(GEOM_H7, SINGLE_ACK);
}

/* program one 6-byte frame at a, so the RAM block before it reaches flash */
static void push_block(uint32_t a)
{
	uint8_t f[8] = { XCP_CMD_PROGRAM, 6 };

	h_set_mta(a);
	nreply = 0;
	link_send(f, 8);
}

/* a frame lost from a block is reported once, nothing after it is written */
static void test_block_gap_writes_nothing(void)
{
	uint8_t f[8];

	setup(GEOM_H7);
	CHECK(h_connect() && h_clear(sim.base, 8192) &&
	      h_set_mta(sim.base + 1024));

	f[0] = XCP_CMD_PROGRAM;
	f[1] = 18;
	memset(&f[2], 0x11, 6);
	nreply = 0;
	link_send(f, 8);
	CHECK(nreply == 0);

	f[0] = XCP_CMD_PROGRAM_NEXT;
	f[1] = 6; /* the frame with 12 left was lost */
	memset(&f[2], 0x22, 6);
	link_send(f, 8);
	CHECK(nreply == 1 && reply_len[0] == 3 && reply[0][0] == XCP_PID_ERR &&
	      reply[0][1] == XCP_ERR_SEQUENCE && reply[0][2] == 12);

	f[1] = 12; /* late, after the gap: dropped silently */
	link_send(f, 8);
	CHECK(nreply == 1);

	push_block(sim.base + 2048);
	push_block(sim.base + 4096);
	uint8_t want[12];

	memset(want, 0x11, 6);
	memset(want + 6, 0xFF, 6);
	CHECK(memcmp(&sim.mem[1024], want, 12) == 0);
}

/* each frame of a block twice (CAN can do that): written once, one answer */
static void test_block_duplicate_ignored(void)
{
	uint8_t f[8], want[18];

	setup(GEOM_NOR);
	CHECK(h_connect() && h_clear(sim.base, 8192) &&
	      h_set_mta(sim.base + 1024));
	nreply = 0;
	for (int i = 0; i < 3; i++) {
		f[0] = i == 0 ? XCP_CMD_PROGRAM : XCP_CMD_PROGRAM_NEXT;
		f[1] = (uint8_t)(18 - 6 * i);
		memset(&f[2], 0x30 + i, 6);
		memset(&want[6 * i], 0x30 + i, 6);
		link_send(f, 8);
		link_send(f, 8);
	}
	CHECK(nreply == 1 && reply_len[0] == 1 && reply[0][0] == XCP_PID_RES);

	push_block(sim.base + 2048);
	push_block(sim.base + 4096);
	CHECK(memcmp(&sim.mem[1024], want, 18) == 0);
}

/* a block ending on a 6-byte frame, then a 6-byte PROGRAM: not a duplicate */
static void test_block_then_short_program(void)
{
	uint8_t f[8], want[18];

	setup(GEOM_NOR);
	CHECK(h_connect() && h_clear(sim.base, 8192) &&
	      h_set_mta(sim.base + 1024));
	nreply = 0;
	for (int i = 0; i < 3; i++) {
		f[0] = (i == 1) ? XCP_CMD_PROGRAM_NEXT : XCP_CMD_PROGRAM;
		f[1] = (i == 0) ? 12 : 6;
		memset(&f[2], 0x40 + i, 6);
		memset(&want[6 * i], 0x40 + i, 6);
		link_send(f, 8);
	}
	CHECK(nreply == 2 && reply[0][0] == XCP_PID_RES &&
	      reply[1][0] == XCP_PID_RES);

	push_block(sim.base + 2048);
	push_block(sim.base + 4096);
	CHECK(memcmp(&sim.mem[1024], want, 18) == 0);
}

/* rewriting what flash already holds is a no-op, other data is refused */
static void test_rewrite_idempotent(void)
{
	uint8_t d[6] = { 1, 2, 3, 4, 5, 6 }, e[6] = { 9, 9, 9, 9, 9, 9 };

	setup(GEOM_H7);
	fb_init(&sim_geometry);
	CHECK(fb_erase(sim.base, 4096));
	CHECK(fb_write(sim.base + 1024, 6, d));
	CHECK(fb_write(sim.base + 2048, 6, d)); /* programs block 1024 */
	CHECK(memcmp(&sim.mem[1024], d, 6) == 0);
	CHECK(fb_write(sim.base + 1024, 6, d)); /* back into a written block */
	CHECK(fb_write(sim.base + 3072, 6, d)); /* program it again: no-op */
	CHECK(sim.violations == 0);
	CHECK(fb_write(sim.base + 1024, 6, e));
	CHECK(!fb_write(sim.base + 2048 + 1024, 6, d)); /* conflict refused */
	CHECK(sim.violations == 0);
}

/* the first block, with vectors and metadata, reaches flash last */
static void test_boot_block_last(void)
{
	setup(GEOM_H7);
	CHECK(h_connect() && h_clear(sim.base, sizeof(img_a)));
	CHECK(write_single_ack(img_a, sizeof(img_a), sim.base));
	/* written, not committed: nothing boots */
	for (int i = 0; i < 8; i++) {
		CHECK(sim.mem[i] == 0xFF);
	}
	CHECK(image_check(NULL) == IMAGE_NONE);
	CHECK(h_commit() == 0);
	CHECK(image_check(NULL) == IMAGE_OK);
}

/* PROGRAM has no sequence, so a frame delivered twice shifts the image:
 * its own CRC no longer matches and it is refused at commit */
static void test_shifted_image_refused(void)
{
	uint8_t f[8] = { XCP_CMD_PROGRAM, 6 };

	setup(GEOM_H7);
	CHECK(h_connect() && h_clear(sim.base, sizeof(img_a)));
	CHECK(write_single_ack(img_a, 3000, sim.base));
	memcpy(&f[2], &img_a[3000], 6);
	host_send(f, 8);
	host_send(f, 8);
	host_flush();
	CHECK(write_single_ack_from(img_a + 3006, sizeof(img_a) - 3006,
	                            sim.base + 3006, false));
	CHECK(h_commit() == XCP_ERR_VERIFY);
	CHECK(image_check(NULL) == IMAGE_NONE);
	dev_reset();
	CHECK(!dev_run(6000));
	CHECK(bootctl_hold() == BOOTCTL_HOLD_NO_IMAGE);
}

/*
 * Power cut at every flash operation of a full flash. After the cut the
 * board either boots an image that is exactly what was flashed, or stays in
 * the bootloader and answers; a read fault (torn H7 word) must not loop.
 * Then a clean flash must succeed.
 */
static void power_cut_sweep(enum sim_geom g, enum mode m)
{
	long         total_ops;
	volatile int cuts = 0, booted = 0, faults = 0;

	setup(g);
	CHECK(flash_image(img_b, sizeof(img_b), m) == 0);
	total_ops = sim.ops;

	for (long run = 0; run < total_ops * 4; run++) {
		long    k = run % total_ops; /* every op, four different cuts */
		jmp_buf env;

		setup(g);
		CHECK(flash_image(img_a, sizeof(img_a), m) == 0);
		dev_reset();
		CHECK(dev_run(6000)); /* A boots */

		dev_reset();
		sim.ops       = 0;
		sim.cut_at    = k;
		sim.seed      = (unsigned)run * 2654435761u + 1;
		sim_reset_env = &env;

		if (setjmp(env) == 0) {
			(void)flash_image(img_b, sizeof(img_b), m);
			sim_reset_env = NULL;
			continue; /* finished before op k: no cut */
		}
		cuts++;
		sim.cut_at = -1;
		if (k & 1) {
			/* a real power cut also loses the retained words */
			dev.ret[0] = dev.ret[1] = 0;
		}

		/* reboot until it boots or holds; a fault costs one reset */
		volatile bool jumped = false, held = false;
		volatile int  r;

		for (r = 0; r < 4 && !jumped && !held; r++) {
			if (setjmp(env) != 0) {
				faults++;
				continue;
			}
			dev_reset();
			jumped = dev_run(6000);
			held   = !jumped;
		}
		CHECK(r < 4 && (jumped || held)); /* never a reset loop */
		if (getenv("SWEEP_DEBUG")) {
			printf("k=%ld jumped=%d hold=%d status=%d faults=%d\n",
			       k, (int)jumped, (int)bootctl_hold(),
			       (int)bootctl_last_status(), (int)faults);
		}

		if (jumped) {
			booted++;
			CHECK(flash_holds(img_b, sizeof(img_b)) ||
			      flash_holds(img_a, sizeof(img_a)));
		} else {
			/* still in the bootloader, and it answers */
			CHECK(bootctl_hold() != BOOTCTL_RUNNING);
		}

		if (setjmp(env) != 0) {
			CHECK(!"fault during the clean reflash");
		}
		CHECK(flash_image(img_b, sizeof(img_b), m) == 0);
		sim_reset_env = NULL;
		dev_reset();
		CHECK(dev_run(6000));
		CHECK(flash_holds(img_b, sizeof(img_b)));
		CHECK(sim.violations == 0);
	}
	sim_reset_env = NULL;
	printf("     %s: %ld ops, %d cuts, %d booted, %d faults\n", cur_test,
	       total_ops, cuts, booted, faults);
	CHECK(cuts > 0);
}

static void test_power_cut_h7_single_ack(void)
{
	power_cut_sweep(GEOM_H7, SINGLE_ACK);
}

static void test_power_cut_h7_block(void)
{
	power_cut_sweep(GEOM_H7, BLOCK);
}

static void test_power_cut_nor_single_ack(void)
{
	power_cut_sweep(GEOM_NOR, SINGLE_ACK);
}

static void test_power_cut_nor_block(void)
{
	power_cut_sweep(GEOM_NOR, BLOCK);
}

/* a torn word in the image faults once, then the board holds */
static void test_fault_holds(void)
{
	jmp_buf      env;
	volatile int faults = 0;

	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == 0);
	memset(&sim.torn[8192], 1, 32);

	sim_reset_env = &env;
	if (setjmp(env) != 0) {
		faults++;
	}
	CHECK(faults < 3);
	dev_reset();
	bool jumped = dev_run(6000);

	sim_reset_env = NULL;
	CHECK(faults == 1);
	CHECK(!jumped);
	CHECK(bootctl_hold() == BOOTCTL_HOLD_FAULT);
	CHECK(dev.notified[BOOTCTL_NFY_FAULT] == 1);
	CHECK(h_connect()); /* reachable */
	CHECK(flash_image(img_b, sizeof(img_b), BLOCK) == 0);
	dev_reset();
	CHECK(dev_run(6000));
}

/* CAN would not start: with nothing to boot, reset and try again; with an
 * application, boot it as usual */
static void test_can_down_resets(void)
{
	setup(GEOM_H7);
	sim_can_up = false;
	dev_reset();
	CHECK(!dev_run(25000));
	CHECK(!dev_reset_requested());
	dev_run(10000);
	CHECK(dev_reset_requested());

	sim_can_up = true;
	CHECK(flash_image(img_a, sizeof(img_a), BLOCK) == 0);
	sim_can_up = false;
	dev.ret[0] = HAPBOOT_STATE_STAY; /* pointless with no CAN */
	dev_reset();
	CHECK(dev_run(6000));
	sim_can_up = true;
}

/* out of boot attempts with CAN dead: the 30 min retry never comes (a
 * reset every can_down_ms), so the application gets booted instead */
static void test_can_down_attempts_boot(void)
{
	setup(GEOM_H7);
	stamp(img_a, sizeof(img_a), 6, 1, HAPBOOT_FLAG_CONFIRMS);
	CHECK(flash_image(img_a, sizeof(img_a), BLOCK) == 0);
	dev.ret[0] = HAPBOOT_STATE_ATTEMPT(3);
	sim_can_up = false;
	dev_reset();
	CHECK(!dev_run(25000));
	CHECK(bootctl_hold() == BOOTCTL_HOLD_ATTEMPTS);
	CHECK(dev_run(10000));
	CHECK(!dev_reset_requested());
	sim_can_up = true;
}

static void test_false_fault_heals(void)
{
	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), BLOCK) == 0);
	dev.ret[1] = HAPBOOT_GUARD_READING;
	dev_reset();
	CHECK(!dev_run(6000));
	CHECK(bootctl_hold() == BOOTCTL_HOLD_FAULT);
	CHECK(!dev_run(1700000));
	CHECK(dev_run(200000)); /* retry_ms later it reads again and boots */
}

/* the host asks to start: the image is read again, the guard notwithstanding */
static void test_reset_starts_after_guard(void)
{
	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), BLOCK) == 0);
	dev.ret[1] = HAPBOOT_GUARD_READING;
	dev_reset();
	CHECK(!dev_run(6000));
	CHECK(bootctl_hold() == BOOTCTL_HOLD_FAULT);
	CHECK(h_connect());
	dev.jumped = false;
	h_reset_app();
	CHECK(dev.jumped);
}

/* a real fault keeps costing one reset per retry_ms, never a loop */
static void test_real_fault_retries(void)
{
	jmp_buf       env;
	volatile int  faults = 0;
	volatile bool jumped = false;

	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), BLOCK) == 0);
	memset(&sim.torn[8192], 1, 32);
	sim_reset_env = &env;
	if (setjmp(env) != 0) {
		faults++;
		dev_reset();
	} else {
		dev_reset();
	}
	/* each reset reads once at autoboot, holds, and reads again after
	 * retry_ms; stop after three faults */
	jumped        = dev_run(faults < 3 ? 4000000 : 6000);
	sim_reset_env = NULL;
	CHECK(!jumped);
	CHECK(faults == 3);
	CHECK(bootctl_hold() == BOOTCTL_HOLD_FAULT);
}

/* the board in the metadata is the host's to check, not the bootloader's */
static void test_any_board(void)
{
	setup(GEOM_H7);
	stamp(img_a, sizeof(img_a), 17, 3, 0);
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == 0);
	CHECK(image_check(NULL) == IMAGE_OK);
	dev_reset();
	CHECK(dev_run(6000));
}

static void test_stamped_crc_checked(void)
{
	setup(GEOM_H7);
	stamp(img_a, sizeof(img_a), 6, 1, 0);
	img_a[5000] ^= 1; /* corrupted after stamping */
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == XCP_ERR_VERIFY);
	CHECK(image_check(NULL) == IMAGE_NONE);
	img_a[5000] ^= 1;
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == 0);
	CHECK(image_check(NULL) == IMAGE_OK);

	/* flash rotting later is caught at boot */
	sim.mem[6000] ^= 0x10;
	dev_reset();
	CHECK(!dev_run(6000));
	CHECK(bootctl_hold() == BOOTCTL_HOLD_BAD_IMAGE);
}

static void test_trial_boot(void)
{
	setup(GEOM_H7);
	stamp(img_a, sizeof(img_a), 6, 1, HAPBOOT_FLAG_CONFIRMS);
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == 0);

	/* the start after flashing was attempt 1; two more never confirm */
	CHECK(dev.ret[0] == HAPBOOT_STATE_ATTEMPT(1));
	for (int i = 2; i <= 3; i++) {
		dev_reset();
		CHECK(dev_run(6000));
		CHECK(dev.ret[0] == HAPBOOT_STATE_ATTEMPT(i));
	}
	dev_reset();
	CHECK(!dev_run(6000));
	CHECK(bootctl_hold() == BOOTCTL_HOLD_ATTEMPTS);
	CHECK(dev.notified[BOOTCTL_NFY_ATTEMPTS] == 1);
	CHECK(h_connect());
	uint8_t dis[1] = { XCP_CMD_DISCONNECT };
	CHECK(cmd_ok(dis, 1));

	/* one more try after retry_ms */
	CHECK(!dev_run(1700000));
	CHECK(dev_run(200000));

	/* a confirmed boot starts the count again */
	dev.ret[0] = HAPBOOT_STATE_CONFIRMED;
	dev_reset();
	CHECK(dev_run(6000));
	CHECK(dev.ret[0] == HAPBOOT_STATE_ATTEMPT(1));
}

static void test_no_confirm_flag_always_boots(void)
{
	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == 0);
	for (int i = 0; i < 10; i++) {
		dev_reset();
		CHECK(dev_run(6000));
		CHECK(dev.ret[0] == 0);
	}
	stamp(img_b, sizeof(img_b), 6, 1, 0); /* build-stamped, no flag */
	CHECK(flash_image(img_b, sizeof(img_b), SINGLE_ACK) == 0);
	for (int i = 0; i < 10; i++) {
		dev_reset();
		CHECK(dev_run(6000));
	}
}

static void test_stay_flag(void)
{
	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), SINGLE_ACK) == 0);
	dev.ret[0] = HAPBOOT_STATE_STAY;
	dev_reset();
	CHECK(dev.ret[0] == 0); /* cleared: one reset only */
	CHECK(!dev_run(55000));
	CHECK(bootctl_staying());
	CHECK(dev_run(10000));
	dev_reset();
	CHECK(dev_run(6000));
}

static void test_idle_host_resets(void)
{
	setup(GEOM_H7);
	CHECK(h_connect());
	CHECK(!dev_run(59000));
	CHECK(!dev_reset_requested());
	uint8_t f[8] = { XCP_CMD_SET_MTA };

	put32(&f[4], sim.base);
	host_send(f, 8); /* any frame keeps it alive */
	CHECK(!dev_run(59000));
	CHECK(!dev_reset_requested());
	dev_run(2000);
	CHECK(dev_reset_requested());
}

static void test_bounds(void)
{
	uint8_t f[8], r[8];

	setup(GEOM_H7);
	CHECK(h_connect());

	/* below and above the partition */
	CHECK(h_set_mta(sim.base - 1024));
	f[0] = XCP_CMD_PROGRAM;
	f[1] = 6;
	CHECK(cmd(f, 8, r) && r[0] == XCP_PID_ERR);
	CHECK(h_set_mta(sim.base + sim.size - 3));
	CHECK(cmd(f, 8, r) && r[0] == XCP_PID_ERR);
	CHECK(!h_clear(sim.base - 0x20000, 0x20000));
	CHECK(!h_clear(sim.base, sim.size + 1));

	uint32_t crc;

	CHECK(!h_crc(0x08000000, 1024, &crc)); /* the bootloader */
	CHECK(!h_crc(sim.base, 0, &crc));

	/* a length byte larger than the frame */
	CHECK(h_set_mta(sim.base));
	f[1] = 6;
	CHECK(cmd(f, 4, r) && r[0] == XCP_PID_ERR &&
	      r[1] == XCP_ERR_OUT_OF_RANGE);
	f[1]   = 7; /* a block: its first 6 bytes, then 1 due */
	nreply = 0;
	link_send(f, 8);
	CHECK(nreply == 0);
	f[0] = XCP_CMD_PROGRAM_NEXT;
	f[1] = 1;
	CHECK(cmd(f, 2, r) && r[0] == XCP_PID_ERR &&
	      r[1] == XCP_ERR_OUT_OF_RANGE);
	f[0] = XCP_CMD_PROGRAM;

	/* short frames for commands with arguments */
	f[0] = XCP_CMD_SET_MTA;
	CHECK(cmd(f, 3, r) && r[0] == XCP_PID_ERR);
	f[0] = XCP_CMD_BUILD_CHECKSUM;
	CHECK(cmd(f, 5, r) && r[0] == XCP_PID_ERR);
	f[0] = 0x42;
	CHECK(cmd(f, 1, r) && r[0] == XCP_PID_ERR &&
	      r[1] == XCP_ERR_CMD_UNKNOWN);
	CHECK(sim.out_of_range == 0);
}

static void test_get_info(void)
{
	uint8_t f[3] = { XCP_CMD_USER_CMD, XCP_USER_GET_INFO, 0 }, r[8];

	setup(GEOM_H7);
	uint8_t c[2] = { XCP_CMD_CONNECT, 0 };

	CHECK(cmd(c, 2, r) && r[1] == XCP_RES_PGM);
	CHECK(cmd(f, 3, r) && r[0] == XCP_PID_RES && r[1] == 0 && r[2] == 2 &&
	      r[7] == XCP_PROTOCOL_LEVEL);
	f[2] = 1;
	CHECK(cmd(f, 3, r) && r[0] == XCP_PID_ERR &&
	      r[1] == XCP_ERR_OUT_OF_RANGE);

	/* PROGRAM_START: master block mode, 43 frames */
	uint8_t ps[1] = { XCP_CMD_PROGRAM_START };

	CHECK(cmd(ps, 1, r) && r[0] == XCP_PID_RES &&
	      r[2] == XCP_COMM_MODE_MASTER_BLOCK && r[4] == XCP_MAX_BS_PGM);
}

/* SET_TX_ID refuses an id CAN cannot send */
static void test_set_tx_id_range(void)
{
	static const struct {
		uint32_t id;
		bool     ok;
	} t[] = {
		{ 0x80000000u | 0x1FFFFFFFu, true },
		{ 0x80000000u | 0x20000000u, false },
		{ 0x7FFu, true },
		{ 0x800u, false },
	};
	uint8_t f[6] = { XCP_CMD_USER_CMD, XCP_USER_SET_TX_ID }, r[8];

	setup(GEOM_H7);
	CHECK(h_connect());
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		dev.tx_id = 0;
		memcpy(&f[2], &t[i].id, 4);
		CHECK(cmd(f, 6, r));
		if (t[i].ok) {
			CHECK(r[0] == XCP_PID_RES && dev.tx_id == t[i].id);
		} else {
			CHECK(r[0] == XCP_PID_ERR &&
			      r[1] == XCP_ERR_OUT_OF_RANGE && !dev.tx_id);
		}
	}
}

/* the commands XCP makes mandatory */
static void test_status_synch(void)
{
	uint8_t g[1] = { XCP_CMD_GET_STATUS }, y[1] = { XCP_CMD_SYNCH }, r[8];
	static const uint8_t status[6] = { XCP_PID_RES, 0, 0, 0, 0, 0 };

	setup(GEOM_H7);
	CHECK(h_connect());
	nreply = 0;
	link_send(g, 1);
	CHECK(nreply == 1 && reply_len[0] == 6 &&
	      memcmp(reply[0], status, 6) == 0);
	CHECK(cmd(y, 1, r) && r[0] == XCP_PID_ERR && r[1] == XCP_ERR_CMD_SYNCH);
}

/* random frames must not crash it, write outside the partition, or keep a
 * clean flash from working afterwards */
static void test_garbage_frames(void)
{
	static const uint8_t cmds[] = {
		XCP_CMD_SET_MTA,
		XCP_CMD_PROGRAM,
		XCP_CMD_PROGRAM_NEXT,
		0xC9,
		XCP_CMD_PROGRAM_CLEAR,
		XCP_CMD_BUILD_CHECKSUM,
		XCP_CMD_USER_CMD,
		XCP_CMD_PROGRAM_START,
		XCP_CMD_PROGRAM_RESET,
		XCP_CMD_GET_STATUS,
		XCP_CMD_SYNCH,
		0xCE,
		0x00,
		0x77,
	};
	unsigned s = 12345;

	setup(GEOM_H7);
	CHECK(flash_image(img_a, sizeof(img_a), BLOCK) == 0);
	CHECK(h_connect());
	for (int i = 0; i < 50000; i++) {
		uint8_t f[8];
		uint8_t n;

		s = s * 1103515245u + 12345u;
		n = (uint8_t)((s >> 16) % 9);
		for (int j = 0; j < 8; j++) {
			s    = s * 1103515245u + 12345u;
			f[j] = (uint8_t)(s >> 16);
		}
		f[0] = cmds[(s >> 8) % sizeof(cmds)];
		if (f[0] == XCP_CMD_SET_MTA && (s & 1)) {
			/* aim at the partition half the time */
			put32(&f[4], sim.base + ((s >> 4) % (sim.size + 64)));
		}
		if (n > 0) {
			host_send(f, n);
		}
		host_flush();
		if (!xcp_connected()) {
			host_send((uint8_t[]){ XCP_CMD_CONNECT, 0 }, 2);
		}
	}
	host_flush();
	CHECK(sim.out_of_range == 0);
	CHECK(flash_image(img_b, sizeof(img_b), BLOCK) == 0);
	dev_reset();
	CHECK(dev_run(6000));
	CHECK(flash_holds(img_b, sizeof(img_b)));
}

struct test {
	const char *name;
	void (*fn)(void);
};

#define T(n) { #n, n }
static const struct test tests[] = {
	T(test_crc32),
	T(test_single_ack_h7),
	T(test_single_ack_nor),
	T(test_block_h7),
	T(test_block_nor),
	T(test_block_lossy_h7),
	T(test_block_lossy_nor),
	T(test_single_ack_lossy_h7),
	T(test_block_gap_writes_nothing),
	T(test_block_duplicate_ignored),
	T(test_block_then_short_program),
	T(test_rewrite_idempotent),
	T(test_boot_block_last),
	T(test_shifted_image_refused),
	T(test_power_cut_h7_single_ack),
	T(test_power_cut_h7_block),
	T(test_power_cut_nor_single_ack),
	T(test_power_cut_nor_block),
	T(test_fault_holds),
	T(test_can_down_resets),
	T(test_can_down_attempts_boot),
	T(test_false_fault_heals),
	T(test_reset_starts_after_guard),
	T(test_real_fault_retries),
	T(test_any_board),
	T(test_stamped_crc_checked),
	T(test_trial_boot),
	T(test_no_confirm_flag_always_boots),
	T(test_stay_flag),
	T(test_idle_host_resets),
	T(test_bounds),
	T(test_get_info),
	T(test_set_tx_id_range),
	T(test_status_synch),
	T(test_garbage_frames),
};

int main(int argc, char **argv)
{
	int run = 0;

	test_verbose = getenv("VERBOSE") != NULL;

	for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
		bool pick = argc < 2;

		for (int a = 1; a < argc; a++) {
			pick |= strcmp(argv[a], tests[i].name) == 0;
		}
		if (!pick) {
			continue;
		}
		int before = failures;

		cur_test = tests[i].name;
		tests[i].fn();
		run++;
		if (failures == before) {
			printf("PASS %s\n", tests[i].name);
		}
	}
	sim_flash_free();
	printf("%d run, %d failed\n", run, failures);
	return failures ? 1 : 0;
}
